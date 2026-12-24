//! A practice opponent: walks around Paris in a guest's or guard's disguise, stopping now and then.
//! When eliminated it returns a few seconds later in a different disguise.
//!
//! versus-wander ROUTE.vrec [server, default 127.0.0.1:7777]
//!
//! ROUTE is a recording made with `versus-bot --record` while a real player walked the route. The
//! path, the walk cycle and the idle stance all come from it, so the bot moves like a real 47.

use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use tokio::net::TcpStream;
use versus::*;

/// Male Paris outfits that exist in a version for 47 (outfit repository ids as raw bytes).
const DISGUISES: [(&str, &str); 7] = [
    ("CICADA bodyguard", "4465c7d2123aa843abc3c7ce51830c1e"),
    ("security guard", "b6c72c99cf4ce84aa467e9b2aabaeeb5"),
    ("stylist", "7a2ae3969a12d64d9b5b3000a58f2a0f"),
    ("event crew", "dbc6aa691e46af4389bc2c27e50d430f"),
    ("palace staff", "77db18208aaaf94b9afb56bdaa161156"),
    ("auction staff", "ed4b66b52a467c41bc076d9d3f666e2d"),
    ("chef", "6132ae261d2ab2498cabd626d0887836"),
];

const TICK: f32 = 1.0 / 30.0;
const RANGE: f32 = std::f32::consts::FRAC_1_SQRT_2;

#[derive(Clone)]
struct Pose {
    pelvis: [f32; 3],
    rot: Vec<[f32; 4]>,
}

impl Pose {
    fn decode(b: &[u8]) -> Option<Pose> {
        if b.len() < 12 || (b.len() - 6) % 6 != 0 {
            return None;
        }
        let i16_at = |i: usize| i16::from_le_bytes([b[i], b[i + 1]]) as f32 / 4096.0;
        let rot = b[6..]
            .chunks_exact(6)
            .map(|c| {
                let bits = c.iter().rev().fold(0u64, |a, &x| a << 8 | x as u64);
                let m = (bits >> 45 & 3) as usize;
                let (mut q, mut sum, mut shift) = ([0f32; 4], 0f32, 30);
                for (k, v) in q.iter_mut().enumerate() {
                    if k != m {
                        *v = ((bits >> shift & 0x7FFF) as f32 / 32767.0 * 2.0 - 1.0) * RANGE;
                        sum += *v * *v;
                        shift -= 15;
                    }
                }
                q[m] = (1.0 - sum).max(0.0).sqrt();
                q
            })
            .collect();
        Some(Pose { pelvis: [i16_at(0), i16_at(2), i16_at(4)], rot })
    }

    fn encode(&self) -> Vec<u8> {
        let mut out = Vec::with_capacity(6 + self.rot.len() * 6);
        for p in self.pelvis {
            out.extend_from_slice(&((p.clamp(-7.9, 7.9) * 4096.0).round() as i16).to_le_bytes());
        }
        for q in &self.rot {
            let m = (0..4).max_by(|&a, &b| q[a].abs().total_cmp(&q[b].abs())).unwrap();
            let sign = if q[m] < 0.0 { -1.0 } else { 1.0 };
            let mut bits = m as u64;
            for (k, v) in q.iter().enumerate() {
                if k != m {
                    let u = (v * sign / RANGE).clamp(-1.0, 1.0) * 0.5 + 0.5;
                    bits = bits << 15 | (u * 32767.0).round() as u64;
                }
            }
            out.extend_from_slice(&bits.to_le_bytes()[..6]);
        }
        out
    }

    fn blend(&self, o: &Pose, t: f32) -> Pose {
        let rot = self
            .rot
            .iter()
            .zip(&o.rot)
            .map(|(a, b)| {
                let s = if a.iter().zip(b).map(|(x, y)| x * y).sum::<f32>() < 0.0 { -t } else { t };
                let q: [f32; 4] = std::array::from_fn(|i| a[i] * (1.0 - t) + b[i] * s);
                let n = q.iter().map(|x| x * x).sum::<f32>().sqrt().max(1e-6);
                q.map(|x| x / n)
            })
            .collect();
        Pose { pelvis: std::array::from_fn(|i| self.pelvis[i] * (1.0 - t) + o.pelvis[i] * t), rot }
    }

    /// 0 = identical.
    fn distance(&self, o: &Pose) -> f32 {
        self.rot.iter().zip(&o.rot).map(|(a, b)| 1.0 - a.iter().zip(b).map(|(x, y)| x * y).sum::<f32>().abs()).sum()
    }
}

struct Route {
    path: Vec<[f32; 3]>, // evenly spaced
    step: f32,
    walk: Vec<Pose>,
    speed: f32,
    idle: Vec<Pose>,
}

fn dist(a: [f32; 3], b: [f32; 3]) -> f32 {
    (0..3).map(|i| (a[i] - b[i]).powi(2)).sum::<f32>().sqrt()
}

fn load(file: &str) -> Route {
    let b = std::fs::read(file).expect("read route");
    let (mut frames, mut i) = (Vec::new(), 0);
    while i + 6 <= b.len() {
        let n = u16::from_le_bytes([b[i + 4], b[i + 5]]) as usize;
        let Some(body) = b.get(i + 6..i + 6 + n) else { break };
        if let Some(Msg::State(s)) = Msg::decode(body)
            && s.flags & FLAG_IN_SCENE != 0
            && let Some(p) = Pose::decode(&s.tail)
        {
            frames.push((s.time as f32 / 1000.0, s.position(), p));
        }
        i += 6 + n;
    }
    assert!(frames.len() > 200, "route too short");
    let speed: Vec<f32> = (0..frames.len())
        .map(|i| {
            let (a, z) = (&frames[i.saturating_sub(3)], &frames[(i + 3).min(frames.len() - 1)]);
            dist(a.1, z.1) / (z.0 - a.0).max(0.01)
        })
        .collect();

    // The steadiest full stride: a window whose ends match in pose while walking at constant speed.
    let mut moving: Vec<f32> = speed.iter().copied().filter(|v| *v > 0.5).collect();
    moving.sort_by(f32::total_cmp);
    let typical = moving[moving.len() / 2];
    let mut best = (f32::MAX, 0, 0);
    for a in 0..frames.len() {
        for len in 24..=50 {
            if a + len >= frames.len() || (a..=a + len).any(|k| (speed[k] - typical).abs() > typical * 0.15) {
                break;
            }
            // Must be a whole stride, not a near-standstill: halfway through, the legs are swapped.
            let opposite = frames[a].2.distance(&frames[a + len / 2].2);
            let score = frames[a].2.distance(&frames[a + len].2) / opposite.max(1e-3);
            if score < best.0 {
                best = (score, a, len);
            }
        }
    }
    assert!(best.2 > 0, "no steady walking in route");
    let walk: Vec<Pose> = frames[best.1..best.1 + best.2].iter().map(|f| f.2.clone()).collect();

    let (mut run, mut longest) = (0, (0, 0));
    for (k, v) in speed.iter().enumerate() {
        run = if *v < 0.02 { run + 1 } else { 0 };
        if run > longest.1 {
            longest = (k + 1 - run, run);
        }
    }
    assert!(longest.1 > 20, "no standing still in route");
    let idle = frames[longest.0 + 10..longest.0 + longest.1].iter().map(|f| f.2.clone()).collect();

    let step = 0.2;
    let mut path = vec![frames[0].1];
    for f in &frames {
        while dist(*path.last().unwrap(), f.1) >= step {
            let l = *path.last().unwrap();
            let t = step / dist(l, f.1);
            path.push(std::array::from_fn(|i| l[i] + (f.1[i] - l[i]) * t));
        }
    }
    println!("route {:.0} m, walking {typical:.2} m/s, stride {} frames (seam {:.3}), idle {} frames",
        path.len() as f32 * step, best.2, best.0, longest.1);
    Route { path, step, walk, speed: typical, idle }
}

struct Rng(u64);
impl Rng {
    fn next(&mut self) -> f32 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        (self.0 >> 40) as f32 / (1u64 << 24) as f32
    }
    fn range(&mut self, a: f32, b: f32) -> f32 {
        a + (b - a) * self.next()
    }
}

/// Play one life. Returns true when eliminated, false when the server went away.
async fn live(r: &Route, server: &str, rng: &mut Rng, disguise: usize, start: Instant) -> std::io::Result<bool> {
    let sock = TcpStream::connect(server).await?;
    sock.set_nodelay(true)?;
    let (mut rd, mut wr) = sock.into_split();
    let (tx, mut rx) = tokio::sync::mpsc::unbounded_channel();
    tokio::spawn(async move {
        while let Ok(Some(m)) = read_msg(&mut rd).await {
            if tx.send(m).is_err() {
                break;
            }
        }
    });
    write_msg(&mut wr, &Msg::Hello { protocol: PROTOCOL_VERSION, name: "practice bot".into() }).await?;
    println!("joined, disguised as {}", DISGUISES[disguise].0);

    let mut me = PlayerState { flags: FLAG_ALIVE, ..Default::default() };
    for (k, o) in me.outfit.iter_mut().enumerate() {
        *o = u8::from_str_radix(&DISGUISES[disguise].1[k * 2..k * 2 + 2], 16).unwrap();
    }
    let end = (r.path.len() - 1) as f32 * r.step;
    let mut at = rng.range(end * 0.3, end);
    let mut target = rng.range(0.0, end);
    let mut wait = rng.range(2.0, 6.0);
    let (mut heading, mut phase, mut gait, mut idle_t) = (rng.range(-3.1, 3.1), 0f32, 0f32, 0f32);
    let mut tick = tokio::time::interval(Duration::from_secs_f32(TICK));
    tick.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Delay);
    let mut peer_in_scene = false;

    loop {
        tokio::select! {
            m = rx.recv() => match m {
                None => return Ok(false),
                Some(Some(Msg::Rooms(rooms))) => if let Some(r) = rooms.iter().find(|r| r.map == "paris" && r.players < r.max) {
                    println!("joining {}'s match", r.host);
                    write_msg(&mut wr, &Msg::Join { room: r.id }).await?;
                },
                Some(Some(Msg::Load { .. })) => write_msg(&mut wr, &Msg::Ready).await?,
                Some(Some(Msg::Died { .. })) => return Ok(true),
                Some(Some(Msg::PeerState { state, .. })) => {
                    let now = state.flags & FLAG_IN_SCENE != 0;
                    if now != peer_in_scene { println!("{}", if now { "player is in the level" } else { "player left the level" }); }
                    peer_in_scene = now;
                }
                Some(Some(Msg::PeerLeft { .. })) => peer_in_scene = false,
                Some(Some(Msg::MatchOver { winner, loser })) => println!("round over: #{winner} beat #{loser}"),
                Some(_) => {}
            },
            _ = tick.tick() => {
                if !peer_in_scene { continue; }
                let walking = wait <= 0.0;
                if walking {
                    let move_by = r.speed * gait * TICK;
                    let left = target - at;
                    if left.abs() <= move_by.max(0.05) {
                        wait = rng.range(3.0, 14.0);
                        target = rng.range(0.0, end);
                    } else {
                        at += move_by * left.signum();
                        phase = (phase + gait) % r.walk.len() as f32;
                    }
                } else {
                    wait -= TICK;
                }
                gait = (gait + if walking { TICK / 0.35 } else { -TICK / 0.35 }).clamp(0.0, 1.0);
                idle_t += 1.0;

                let sample = |d: f32| {
                    let f = (d / r.step).clamp(0.0, (r.path.len() - 1) as f32);
                    let (i, t) = (f as usize, f.fract());
                    let (a, b) = (r.path[i], r.path[(i + 1).min(r.path.len() - 1)]);
                    [a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t]
                };
                let pos = sample(at);
                if walking {
                    // Look a little ahead so corners are rounded off.
                    let ahead = sample(at + 0.6 * (target - at).signum());
                    let (dx, dy) = (ahead[0] - pos[0], ahead[1] - pos[1]);
                    if dx.hypot(dy) > 0.05 {
                        let turn = (dy.atan2(dx) - heading + std::f32::consts::PI).rem_euclid(std::f32::consts::TAU) - std::f32::consts::PI;
                        heading += turn.clamp(-4.5 * TICK, 4.5 * TICK);
                    }
                }
                let (s, c) = heading.sin_cos();
                // Character frame: forward = -Y, left = +X.
                me.matrix = [-s, c, 0.0, 0.0, -c, -s, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, pos[0], pos[1], pos[2], 1.0];

                let n = r.walk.len();
                let w = r.walk[phase as usize % n].blend(&r.walk[(phase as usize + 1) % n], phase.fract());
                let m = r.idle.len() - 1; // back and forth, so it never jumps
                let k = idle_t as usize % (2 * m);
                let still = &r.idle[if k <= m { k } else { 2 * m - k }];
                me.tail = still.blend(&w, gait * gait * (3.0 - 2.0 * gait)).encode();
                me.flags = FLAG_ALIVE | FLAG_IN_SCENE;
                me.time = start.elapsed().as_millis() as u32;
                write_msg(&mut wr, &Msg::State(me.clone())).await?;
            }
        }
    }
}

#[tokio::main]
async fn main() {
    let mut a = std::env::args().skip(1);
    let route = load(&a.next().expect("usage: versus-wander ROUTE.vrec [server]"));
    let server = a.next().unwrap_or_else(|| "127.0.0.1:7777".into());
    let start = Instant::now();
    let seed = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_nanos() as u64 | 1;
    let mut rng = Rng(seed);
    let mut disguise = (rng.next() * DISGUISES.len() as f32) as usize % DISGUISES.len();
    loop {
        match live(&route, &server, &mut rng, disguise, start).await {
            Ok(true) => println!("eliminated! back in 15 seconds with a new disguise"),
            Ok(false) => println!("disconnected, retrying"),
            Err(e) => println!("connection problem ({e}), retrying"),
        }
        disguise = (disguise + 1 + (rng.next() * (DISGUISES.len() - 1) as f32) as usize) % DISGUISES.len();
        tokio::time::sleep(Duration::from_secs(15)).await;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pose_survives_encoding() {
        let mut rng = Rng(12345);
        let rot = (0..112)
            .map(|_| {
                let q: [f32; 4] = std::array::from_fn(|_| rng.range(-1.0, 1.0));
                let n = q.iter().map(|x| x * x).sum::<f32>().sqrt();
                q.map(|x| x / n)
            })
            .collect();
        let p = Pose { pelvis: [0.1, -0.2, 0.96], rot };
        let e = p.encode();
        assert_eq!(e.len(), 678);
        let d = Pose::decode(&e).unwrap();
        assert!(p.distance(&d) < 1e-3, "{}", p.distance(&d));
        assert!((d.pelvis[2] - 0.96).abs() < 1e-3);
    }
}
