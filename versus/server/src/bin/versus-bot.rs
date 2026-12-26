//! Fake second player for testing the Versus mod with a single game instance.
//!
//! versus-bot [--server ADDR] [--name NAME] [--forward M] [--right M]
//!            [--copy-outfit] [--kill-after SECS] [--die-after SECS] [--duration SECS]
//!
//!            [--hold]  (stand still with its back to the peer, e.g. to test takedowns)
//!            [--far] [--record FILE] [--replay FILE [--shift X,Y,Z]]
//!
//! --record saves what the real player streams (state, pose, NPCs); --replay plays such a file
//! back as the opponent, so a player's real moves can be tested against the game itself.
//! --far stands 1 km away, so the real player's game owns every NPC while recording.
//!
//! Without --replay it mirrors the first peer it sees: stands FORWARD metres in front of and RIGHT
//! metres to the right of the peer (Glacier character frame: forward = -Y, left = +X),
//! facing the peer, optionally wearing the peer's outfit, and optionally claims a
//! kill on the peer KILL-AFTER seconds after the peer is in a scene.

use std::time::{Duration, Instant};

use tokio::net::TcpStream;
use tokio::time::interval;
use versus::*;

struct Opts {
    server: String,
    name: String,
    forward: f32,
    right: f32,
    copy_outfit: bool,
    kill_after: Option<f32>,
    die_after: Option<f32>,
    duration: f32,
    record: Option<String>,
    replay: Option<String>,
    shift: [f32; 3],
    hold: bool,
}

fn parse() -> Opts {
    let mut o = Opts {
        server: "127.0.0.1:7777".into(),
        name: "bot".into(),
        forward: 3.0,
        right: 1.0,
        copy_outfit: false,
        kill_after: None,
        die_after: None,
        duration: 120.0,
        record: None,
        replay: None,
        shift: [0.0; 3],
        hold: false,
    };
    let mut a = std::env::args().skip(1);
    while let Some(k) = a.next() {
        match k.as_str() {
            "--server" => o.server = a.next().expect("--server ADDR"),
            "--name" => o.name = a.next().expect("--name NAME"),
            "--forward" => o.forward = a.next().and_then(|v| v.parse().ok()).expect("--forward M"),
            "--right" => o.right = a.next().and_then(|v| v.parse().ok()).expect("--right M"),
            "--hold" => o.hold = true,
            "--far" => o.forward = 1000.0,
            "--record" => o.record = Some(a.next().expect("--record FILE")),
            "--replay" => o.replay = Some(a.next().expect("--replay FILE")),
            "--shift" => {
                let v = a.next().expect("--shift X,Y,Z");
                for (i, p) in v.split(',').take(3).enumerate() {
                    o.shift[i] = p.parse().expect("--shift X,Y,Z");
                }
            }
            "--copy-outfit" => o.copy_outfit = true,
            "--kill-after" => o.kill_after = a.next().and_then(|v| v.parse().ok()),
            "--die-after" => o.die_after = a.next().and_then(|v| v.parse().ok()),
            "--duration" => o.duration = a.next().and_then(|v| v.parse().ok()).expect("--duration SECS"),
            _ => panic!("unknown argument {k}"),
        }
    }
    o
}

fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

/// Recording: repeated [u32 ms since start][frame as on the wire, in client->server form].
fn load(path: &str, shift: [f32; 3]) -> Vec<(u32, Msg)> {
    let b = std::fs::read(path).expect("read recording");
    let mut out = Vec::new();
    let mut i = 0;
    while i + 6 <= b.len() {
        let t = u32::from_le_bytes(b[i..i + 4].try_into().unwrap());
        let n = u16::from_le_bytes(b[i + 4..i + 6].try_into().unwrap()) as usize;
        let Some(body) = b.get(i + 6..i + 6 + n) else { break };
        if let Some(mut m) = Msg::decode(body) {
            if let Msg::State(s) = &mut m {
                for k in 0..3 {
                    s.matrix[12 + k] += shift[k];
                }
                s.standin = 0;
            }
            out.push((t, m));
        }
        i += 6 + n;
    }
    out
}

#[tokio::main]
async fn main() -> std::io::Result<()> {
    let o = parse();
    let sock = TcpStream::connect(&o.server).await?;
    sock.set_nodelay(true)?;
    let (mut rd, mut wr) = sock.into_split();
    // read_msg isn't cancel-safe, so it must not sit in select! directly.
    let (in_tx, mut in_rx) = tokio::sync::mpsc::unbounded_channel();
    tokio::spawn(async move {
        loop {
            let m = read_msg(&mut rd).await;
            let end = !matches!(m, Ok(Some(_)));
            if in_tx.send(m).is_err() || end {
                break;
            }
        }
    });
    write_msg(&mut wr, &Msg::Hello { protocol: PROTOCOL_VERSION, name: o.name.clone() }).await?;
    println!("bot: connected to {}", o.server);

    let start = Instant::now();
    let mut tick = interval(Duration::from_millis(33));
    let mut me = PlayerState::default();
    me.flags = FLAG_ALIVE;
    let mut peer: Option<(u32, PlayerState)> = None;
    let mut peer_in_scene_at: Option<Instant> = None;
    let mut kill_sent = false;
    let mut over_at: Option<Instant> = None;
    let mut reported_peer = false;

    let recording = o.replay.as_deref().map(|p| load(p, o.shift)).unwrap_or_default();
    if o.replay.is_some() {
        println!("bot: replaying {} frames", recording.len());
    }
    let mut held = false;
    let mut next = 0;
    let mut held_frames = 0;
    let (mut npc_frames, mut npc_bytes, mut pose_bytes) = (0usize, 0usize, 0usize);
    let mut rec = Vec::new();

    loop {
        // Record what the real player sends us, in the form we'd send it ourselves.
        let mut save = |m: Msg| {
            if o.record.is_some() {
                rec.extend_from_slice(&(start.elapsed().as_millis() as u32).to_le_bytes());
                rec.extend_from_slice(&m.encode());
            }
        };
        tokio::select! {
            msg = in_rx.recv() => {
                match msg.unwrap_or(Ok(None))? {
                    None => { println!("bot: server closed"); break; }
                    Some(None) => {}
                    Some(Some(m)) => match m {
                        Msg::Welcome { id } => println!("bot: welcome, my id = {id}"),
                        // Join the first match with a free place; the "level" loads instantly.
                        Msg::Rooms(rooms) => if let Some(r) = rooms.iter().find(|r| r.players < r.max) {
                            println!("bot: joining {}'s match on {}", r.host, r.map);
                            write_msg(&mut wr, &Msg::Join { room: r.id }).await?;
                        },
                        Msg::Load { map, slot, .. } => { println!("bot: loading {map}, starting place {slot}"); write_msg(&mut wr, &Msg::Ready).await?; }
                        Msg::Go { seconds } => println!("bot: round starts in {seconds} s"),
                        Msg::PeerHeld { from, data } => {
                            held_frames += 1;
                            if held_frames == 1 { println!("bot: held by #{from} ({} bytes)", data.len()); }
                        }
                        Msg::Room(_) => {}
                        Msg::PeerJoined { id, name } => println!("bot: peer #{id} joined ({name})"),
                        Msg::PeerLeft { id } => println!("bot: peer #{id} left"),
                        Msg::PeerNpcs { data, .. } => { npc_frames += 1; npc_bytes += data.len(); save(Msg::Npcs(data)); }
                        Msg::PeerNpcDown { data, .. } => { println!("bot: NPC down {}", hex(&data)); save(Msg::NpcDown(data)); }
                        Msg::PeerState { id, state } => {
                            pose_bytes = state.tail.len();
                            save(Msg::State(state.clone()));
                            if state.flags & FLAG_IN_SCENE != 0 && peer_in_scene_at.is_none() {
                                peer_in_scene_at = Some(Instant::now());
                                let p = state.position();
                                println!("bot: peer #{id} in scene at ({:.2}, {:.2}, {:.2}) outfit={} charset={} variation={}",
                                    p[0], p[1], p[2], hex(&state.outfit), state.charset, state.variation);
                                reported_peer = true;
                            }
                            peer = Some((id, state));
                        }
                        Msg::Died { killer } => { println!("bot: I was eliminated by #{killer}"); me.flags &= !FLAG_ALIVE; }
                        Msg::MatchOver { winner, loser } => {
                            println!("bot: MATCH OVER winner=#{winner} loser=#{loser}");
                            over_at.get_or_insert(Instant::now());
                        }
                        other => println!("bot: {other:?}"),
                    },
                }
            }
            _ = tick.tick() => {
                if o.replay.is_some() {
                    let now = start.elapsed().as_millis() as u32;
                    while next < recording.len() && recording[next].0 <= now {
                        write_msg(&mut wr, &recording[next].1).await?;
                        next += 1;
                    }
                    if next == recording.len() { println!("bot: replay finished"); break; }
                } else if let Some((pid, ps)) = &peer {
                    let pid = *pid;
                    let in_scene = ps.flags & FLAG_IN_SCENE != 0;
                    if !(o.hold && held && in_scene) {
                    held = in_scene;
                    me.matrix = ps.matrix;
                    // Turn around to face the peer (negate the two horizontal axes).
                    if !o.hold { for i in 0..4 { me.matrix[i] = -ps.matrix[i]; me.matrix[4 + i] = -ps.matrix[4 + i]; } }
                    // forward = -Y axis (row 1), left = +X axis (row 0)
                    for i in 0..3 {
                        me.matrix[12 + i] = ps.matrix[12 + i] - ps.matrix[4 + i] * o.forward - ps.matrix[i] * o.right;
                    }
                    me.tail = ps.tail.clone();
                    }
                    if o.copy_outfit {
                        me.outfit = ps.outfit; me.charset = ps.charset; me.variation = ps.variation;
                    }
                    me.flags = (me.flags & FLAG_ALIVE) | if in_scene { FLAG_IN_SCENE } else { 0 };
                    me.time = start.elapsed().as_millis() as u32;
                    write_msg(&mut wr, &Msg::State(me.clone())).await?;

                    if let (Some(d), Some(t0)) = (o.die_after, peer_in_scene_at) {
                        if t0.elapsed().as_secs_f32() >= d && me.flags & FLAG_ALIVE != 0 {
                            println!("bot: dying (not by a player)");
                            me.flags &= !FLAG_ALIVE;
                        }
                    }
                    if let (Some(k), Some(t0), false) = (o.kill_after, peer_in_scene_at, kill_sent) {
                        if t0.elapsed().as_secs_f32() >= k && me.flags & FLAG_ALIVE != 0 {
                            println!("bot: claiming kill on #{pid}");
                            write_msg(&mut wr, &Msg::Kill { victim: pid }).await?;
                            kill_sent = true;
                        }
                    }
                }
                if over_at.is_some_and(|t| t.elapsed() > Duration::from_secs(3))
                    || start.elapsed().as_secs_f32() > o.duration {
                    break;
                }
            }
        }
    }
    if !reported_peer {
        println!("bot: never saw a peer in a scene");
    }
    if let Some(p) = &o.record {
        std::fs::write(p, &rec)?;
        println!("bot: recorded {} bytes to {p}", rec.len());
    }
    println!("bot: held for {held_frames} frames");
    println!("bot: received {npc_frames} NPC frames ({npc_bytes} bytes), last pose {pose_bytes} bytes");
    println!("bot: done");
    Ok(())
}
