//! The match server: keeps a list of matches players can create and join, relays each match's
//! player and NPC streams, and referees eliminations.
//! Used by the standalone `versus-server` and, embedded in the mod, by a hosting player.

use std::collections::{BTreeMap, HashMap};
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use tokio::net::{TcpListener, TcpStream};
use tokio::sync::mpsc;

use crate::{read_msg, Msg, RoomInfo, RoomState, FLAG_ALIVE, FLAG_IN_SCENE, PROTOCOL_VERSION};

/// The mod shows one opponent at a time.
const MAX_PLAYERS: usize = 2;
const MAX_ROOMS: usize = 64;
/// Grace period once everyone is in the level.
const COUNTDOWN: u8 = 5;
/// Queue limit for continuous streams (states, NPCs); about half a second of traffic.
const MAX_PENDING: usize = 32;

struct Client {
    name: String,
    tx: mpsc::UnboundedSender<Vec<u8>>,
    /// Frames queued but not yet written; streams are dropped when a client falls behind.
    pending: Arc<AtomicUsize>,
    joined: bool,
    room: Option<u32>,
    /// Which of the round's starting places is theirs; no two players in a match have the same.
    slot: u8,
    /// In the level and not eliminated.
    alive: bool,
    in_level: bool,
}

impl Client {
    fn queue(&self, frame: Vec<u8>) {
        self.pending.fetch_add(1, Ordering::Relaxed);
        let _ = self.tx.send(frame);
    }
}

struct Room {
    host: u32,
    map: String,
    players: Vec<u32>, // in order of joining
    playing: bool,
    /// Chosen anew for every round; decides the starting places.
    seed: u32,
    /// Eliminations count from this moment; None while waiting for players to load.
    live_at: Option<Instant>,
}

#[derive(Default)]
struct State {
    clients: HashMap<u32, Client>,
    rooms: BTreeMap<u32, Room>,
    next_client: u32,
    next_room: u32,
}

type Shared = Arc<Mutex<State>>;

fn log(msg: impl AsRef<str>) {
    let t = SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default();
    println!("[{}.{:03}] {}", t.as_secs(), t.subsec_millis(), msg.as_ref());
}

fn clean_map(map: &str) -> Option<String> {
    let ok = !map.is_empty() && map.len() <= 32 && map.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_');
    ok.then(|| map.to_owned())
}

impl State {
    fn send(&self, id: u32, m: &Msg) {
        if let Some(c) = self.clients.get(&id) {
            c.queue(m.encode());
        }
    }

    fn room_of(&self, id: u32) -> Option<u32> {
        self.clients.get(&id)?.room
    }

    fn others(&self, id: u32) -> impl Iterator<Item = u32> + '_ {
        self.room_of(id).and_then(|r| self.rooms.get(&r)).into_iter().flat_map(|r| r.players.iter().copied()).filter(move |p| *p != id)
    }

    fn to_others(&self, id: u32, m: &Msg) {
        let frame = m.encode();
        for p in self.others(id) {
            self.clients[&p].queue(frame.clone());
        }
    }

    /// Send a superseded-by-the-next-one update; skipped for clients that can't keep up.
    fn stream(&self, to: impl Iterator<Item = u32>, m: &Msg) {
        let frame = m.encode();
        for c in to.filter_map(|p| self.clients.get(&p)) {
            if c.pending.load(Ordering::Relaxed) < MAX_PENDING {
                c.queue(frame.clone());
            }
        }
    }

    fn to_room(&self, room: u32, m: &Msg) {
        let frame = m.encode();
        for p in &self.rooms[&room].players {
            self.clients[p].queue(frame.clone());
        }
    }

    /// Tell everyone who is choosing a match what there is to choose from.
    fn send_list(&self) {
        let list = Msg::Rooms(
            self.rooms
                .iter()
                .map(|(id, r)| RoomInfo {
                    id: *id,
                    host: self.clients[&r.host].name.clone(),
                    map: r.map.clone(),
                    players: r.players.len() as u8,
                    max: MAX_PLAYERS as u8,
                    playing: r.playing,
                })
                .collect(),
        )
        .encode();
        for c in self.clients.values().filter(|c| c.joined && c.room.is_none()) {
            c.queue(list.clone());
        }
    }

    fn send_room(&self, room: u32) {
        let r = &self.rooms[&room];
        let players = r.players.iter().map(|p| (*p, self.clients[p].name.clone(), self.clients[p].in_level)).collect();
        self.to_room(room, &Msg::Room(Some(RoomState { id: room, host: r.host, map: r.map.clone(), playing: r.playing, players })));
    }

    fn enter(&mut self, id: u32, room: u32) {
        let name = self.clients[&id].name.clone();
        let present = self.rooms[&room].players.clone();
        let slot = (0..).find(|s| present.iter().all(|p| self.clients[p].slot != *s)).unwrap();
        self.rooms.get_mut(&room).unwrap().players.push(id);
        let c = self.clients.get_mut(&id).unwrap();
        c.room = Some(room);
        c.slot = slot;
        c.alive = false;
        c.in_level = false;
        for p in present {
            self.send(id, &Msg::PeerJoined { id: p, name: self.clients[&p].name.clone() });
            self.send(p, &Msg::PeerJoined { id, name: name.clone() });
        }
        self.send_room(room);
        if self.rooms[&room].playing {
            // Joining a match that is under way: load the level right away.
            self.rooms.get_mut(&room).unwrap().live_at = None;
            let r = &self.rooms[&room];
            self.send(id, &Msg::Load { map: r.map.clone(), seed: r.seed, slot });
        }
    }

    fn leave(&mut self, id: u32) {
        let Some(room) = self.room_of(id) else { return };
        self.to_others(id, &Msg::PeerLeft { id });
        let c = self.clients.get_mut(&id).unwrap();
        (c.room, c.alive, c.in_level) = (None, false, false);
        self.send(id, &Msg::Room(None));
        let r = self.rooms.get_mut(&room).unwrap();
        r.players.retain(|p| *p != id);
        match r.players.first() {
            None => {
                self.rooms.remove(&room);
                log(format!("match {room} closed"));
            }
            Some(&next) => {
                if r.host == id {
                    r.host = next; // the match goes on under a new host
                }
                self.send_room(room);
            }
        }
    }

    fn eliminate(&mut self, room: u32, winner: u32, loser: u32) {
        self.clients.get_mut(&loser).unwrap().alive = false;
        self.to_room(room, &Msg::MatchOver { winner, loser });
        self.rooms.get_mut(&room).unwrap().live_at = None;
    }

    /// Start the countdown once every player is in the level and alive.
    fn try_go(&mut self, room: u32) {
        let r = &self.rooms[&room];
        if r.players.len() >= 2 && r.live_at.is_none() && r.players.iter().all(|p| self.clients[p].alive) {
            self.rooms.get_mut(&room).unwrap().live_at = Some(Instant::now() + Duration::from_secs(COUNTDOWN as u64));
            log(format!("match {room}: everyone is in, starting"));
            self.to_room(room, &Msg::Go { seconds: COUNTDOWN });
        }
    }
}

/// Never 0, which the mod takes as "no seed".
fn random_seed() -> u32 {
    use std::hash::{BuildHasher, Hasher};
    // std seeds every RandomState differently
    (std::collections::hash_map::RandomState::new().build_hasher().finish() as u32).max(1)
}

fn handle_msg(shared: &Shared, id: u32, msg: Msg) -> bool {
    let mut guard = shared.lock().unwrap_or_else(|e| e.into_inner());
    let m = &mut *guard;

    if let Msg::Hello { protocol, name } = msg {
        if protocol != PROTOCOL_VERSION {
            log(format!("#{id} uses protocol {protocol}, this server {PROTOCOL_VERSION}; dropping"));
            return false;
        }
        let c = m.clients.get_mut(&id).unwrap();
        c.name = if name.trim().is_empty() { format!("player {id}") } else { name };
        c.joined = true;
        log(format!("#{id} is '{}'", c.name));
        m.send(id, &Msg::Welcome { id });
        m.send_list();
        return true;
    }
    if !m.clients[&id].joined {
        return true;
    }
    let room = m.room_of(id);

    match (msg, room) {
        (Msg::Create { map }, None) => {
            let Some(map) = clean_map(&map) else { return true };
            if m.rooms.len() >= MAX_ROOMS {
                return true;
            }
            m.next_room += 1;
            let room = m.next_room;
            log(format!("#{id} opened match {room} on {map}"));
            m.rooms.insert(room, Room { host: id, map, players: Vec::new(), playing: false, seed: 0, live_at: None });
            m.enter(id, room);
            m.send_list();
        }
        (Msg::Join { room }, None) => {
            if m.rooms.get(&room).is_some_and(|r| r.players.len() < MAX_PLAYERS) {
                log(format!("#{id} joined match {room}"));
                m.enter(id, room);
            }
            m.send_list(); // also corrects a stale list after a failed attempt
        }
        (Msg::Leave, Some(_)) => {
            m.leave(id);
            m.send_list();
        }
        (Msg::SetMap { map }, Some(room)) => {
            let r = m.rooms.get_mut(&room).unwrap();
            if let (true, Some(map)) = (r.host == id, clean_map(&map)) {
                r.map = map;
                m.send_room(room);
                m.send_list();
            }
        }
        (Msg::Start, Some(room)) if m.rooms[&room].host == id => {
            let r = m.rooms.get_mut(&room).unwrap();
            r.playing = true;
            r.live_at = None;
            r.seed = random_seed();
            let (map, seed, players) = (r.map.clone(), r.seed, r.players.clone());
            for p in &players {
                let c = m.clients.get_mut(p).unwrap();
                (c.alive, c.in_level) = (false, false);
            }
            log(format!("match {room} starts on {map} with {} player(s)", players.len()));
            m.send_room(room);
            for p in &players {
                m.send(*p, &Msg::Load { map: map.clone(), seed, slot: m.clients[p].slot });
            }
            m.send_list();
        }
        (Msg::Ready, Some(room)) => {
            let c = m.clients.get_mut(&id).unwrap();
            let returning = c.in_level;
            let name = c.name.clone();
            (c.alive, c.in_level) = (true, true);
            if returning {
                // Restarted the level: the others start a new round against them.
                m.rooms.get_mut(&room).unwrap().live_at = None;
                m.to_others(id, &Msg::PeerJoined { id, name });
            }
            m.send_room(room);
            m.try_go(room);
        }
        (Msg::State(state), Some(room)) => {
            let flags = state.flags;
            m.stream(m.others(id), &Msg::PeerState { id, state });

            // Dying to anything (a guard, a fall, an explosion) while in the level loses the round.
            let died = flags & FLAG_IN_SCENE != 0 && flags & FLAG_ALIVE == 0;
            if died && m.clients[&id].alive {
                let winner = m.others(id).find(|p| m.clients[p].alive);
                match winner {
                    Some(winner) => {
                        log(format!("#{id} died (not by a player); #{winner} wins"));
                        m.eliminate(room, winner, id);
                    }
                    None => m.clients.get_mut(&id).unwrap().alive = false,
                }
            }
        }
        (Msg::Npcs(data), Some(_)) => m.stream(m.others(id), &Msg::PeerNpcs { id, data }),
        (Msg::Bodies(data), Some(_)) => m.stream(m.others(id), &Msg::PeerBodies { id, data }),
        (Msg::NpcDown(data), Some(_)) => m.to_others(id, &Msg::PeerNpcDown { id, data }),
        (Msg::Held { to, data }, Some(room)) => {
            if to != id && m.room_of(to) == Some(room) {
                m.stream(std::iter::once(to), &Msg::PeerHeld { from: id, data });
            }
        }
        (Msg::Kill { victim }, Some(room)) => {
            let live = m.rooms[&room].live_at.is_some_and(|t| Instant::now() >= t);
            let valid = victim != id && m.room_of(victim) == Some(room) && m.clients[&id].alive && m.clients[&victim].alive;
            if live && valid {
                log(format!("#{id} eliminated #{victim}"));
                m.send(victim, &Msg::Died { killer: id });
                m.eliminate(room, id, victim);
            } else {
                log(format!("#{id} kill claim on #{victim} rejected (round live: {live}, both alive: {valid})"));
            }
        }
        _ => {} // e.g. a stream still in flight after leaving
    }
    true
}

async fn serve(shared: Shared, sock: TcpStream) {
    let _ = sock.set_nodelay(true);
    let peer = sock.peer_addr().map(|a| a.to_string()).unwrap_or_default();
    let (mut rd, mut wr) = sock.into_split();
    let (tx, mut rx) = mpsc::unbounded_channel::<Vec<u8>>();
    let pending = Arc::new(AtomicUsize::new(0));

    let id = {
        let mut m = shared.lock().unwrap_or_else(|e| e.into_inner());
        m.next_client += 1;
        let id = m.next_client;
        let c = Client { name: String::new(), tx, pending: pending.clone(), joined: false, room: None, slot: 0, alive: false, in_level: false };
        m.clients.insert(id, c);
        id
    };
    log(format!("#{id} connected from {peer}"));

    let writer = tokio::spawn(async move {
        use tokio::io::AsyncWriteExt;
        while let Some(frame) = rx.recv().await {
            pending.fetch_sub(1, Ordering::Relaxed);
            if wr.write_all(&frame).await.is_err() {
                break;
            }
        }
    });

    loop {
        match read_msg(&mut rd).await {
            Ok(Some(Some(msg))) => {
                if !handle_msg(&shared, id, msg) {
                    break;
                }
            }
            Ok(Some(None)) => log(format!("#{id} sent an unknown message")),
            Ok(None) => break,
            Err(e) => {
                log(format!("#{id} read error: {e}"));
                break;
            }
        }
    }

    {
        let mut m = shared.lock().unwrap_or_else(|e| e.into_inner());
        m.leave(id);
        m.clients.remove(&id);
        m.send_list();
    }
    writer.abort();
    log(format!("#{id} disconnected"));
}

/// Bind every address, then serve forever. Fails if any address can't be bound.
pub async fn run(addrs: Vec<String>) -> std::io::Result<()> {
    let shared: Shared = Arc::default();
    let mut tasks = Vec::new();
    for addr in addrs {
        let listener = TcpListener::bind(&addr).await?;
        log(format!("versus-server listening on {addr}"));
        let shared = shared.clone();
        tasks.push(tokio::spawn(async move {
            loop {
                match listener.accept().await {
                    Ok((sock, _)) => {
                        tokio::spawn(serve(shared.clone(), sock));
                    }
                    Err(e) => {
                        log(format!("accept error: {e}"));
                        tokio::time::sleep(Duration::from_millis(200)).await;
                    }
                }
            }
        }));
    }
    for t in tasks {
        let _ = t.await;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{write_msg, PlayerState};
    use tokio::net::tcp::{OwnedReadHalf, OwnedWriteHalf};

    struct Player(OwnedReadHalf, OwnedWriteHalf, u32);
    impl Player {
        async fn connect(port: u16, name: &str) -> Player {
            let (r, mut w) = TcpStream::connect(("127.0.0.1", port)).await.unwrap().into_split();
            write_msg(&mut w, &Msg::Hello { protocol: PROTOCOL_VERSION, name: name.into() }).await.unwrap();
            let mut p = Player(r, w, 0);
            let Msg::Welcome { id } = p.until(|m| matches!(m, Msg::Welcome { .. })).await else { unreachable!() };
            p.2 = id;
            p
        }
        async fn say(&mut self, m: Msg) {
            write_msg(&mut self.1, &m).await.unwrap();
        }
        async fn until(&mut self, f: impl Fn(&Msg) -> bool) -> Msg {
            tokio::time::timeout(Duration::from_secs(8), async {
                loop {
                    let m = read_msg(&mut self.0).await.unwrap().unwrap().unwrap();
                    if f(&m) {
                        return m;
                    }
                }
            })
            .await
            .expect("expected message never came")
        }
    }

    #[tokio::test]
    async fn a_whole_match() {
        let port = std::net::TcpListener::bind("127.0.0.1:0").unwrap().local_addr().unwrap().port();
        tokio::spawn(run(vec![format!("127.0.0.1:{port}")]));
        tokio::time::sleep(Duration::from_millis(100)).await;

        let (mut a, mut b, mut c) = (Player::connect(port, "a").await, Player::connect(port, "b").await, Player::connect(port, "c").await);
        a.say(Msg::Create { map: "paris".into() }).await;
        // Others see it in the list and one joins; a third doesn't fit.
        let Msg::Rooms(list) = b.until(|m| matches!(m, Msg::Rooms(r) if !r.is_empty())).await else { unreachable!() };
        assert_eq!((list[0].host.as_str(), list[0].map.as_str(), list[0].players), ("a", "paris", 1));
        b.say(Msg::Join { room: list[0].id }).await;
        a.until(|m| *m == Msg::PeerJoined { id: b.2, name: "b".into() }).await;
        c.until(|m| matches!(m, Msg::Rooms(r) if r.iter().any(|r| r.players == 2))).await;
        c.say(Msg::Join { room: list[0].id }).await;
        c.until(|m| matches!(m, Msg::Rooms(r) if r.iter().any(|r| r.players == 2))).await;

        // Only the host picks the map and starts.
        b.say(Msg::SetMap { map: "bangkok".into() }).await;
        b.say(Msg::Start).await;
        a.say(Msg::SetMap { map: "sapienza".into() }).await;
        a.say(Msg::Start).await;
        // Everybody gets the round's seed and a slot of their own.
        let Msg::Load { map, seed, slot: 0 } = a.until(|m| matches!(m, Msg::Load { .. })).await else { panic!() };
        assert!(map == "sapienza" && seed != 0);
        assert_eq!(b.until(|m| matches!(m, Msg::Load { .. })).await, Msg::Load { map, seed, slot: 1 });

        // The round begins when both are in the level; early kills don't count.
        a.say(Msg::Ready).await;
        b.say(Msg::Ready).await;
        a.until(|m| matches!(m, Msg::Go { .. })).await;
        b.until(|m| matches!(m, Msg::Go { .. })).await;
        a.say(Msg::Kill { victim: b.2 }).await;
        let alive = PlayerState { flags: FLAG_ALIVE | FLAG_IN_SCENE, ..Default::default() };
        a.say(Msg::State(alive.clone())).await;
        b.until(|m| matches!(m, Msg::PeerState { .. })).await; // and no Died before it
        a.say(Msg::Held { to: b.2, data: vec![7; 9] }).await;
        b.until(|m| *m == Msg::PeerHeld { from: 1, data: vec![7; 9] }).await;
        tokio::time::sleep(Duration::from_secs(COUNTDOWN as u64)).await;
        a.say(Msg::Kill { victim: b.2 }).await;
        b.until(|m| *m == Msg::Died { killer: 1 }).await;
        a.until(|m| *m == Msg::MatchOver { winner: 1, loser: 2 }).await;

        // Restarting the level starts a new round, and dying to a guard loses it.
        b.say(Msg::Ready).await;
        a.until(|m| matches!(m, Msg::PeerJoined { .. })).await;
        b.until(|m| matches!(m, Msg::Go { .. })).await;
        a.say(Msg::State(PlayerState { flags: FLAG_IN_SCENE, ..alive })).await;
        b.until(|m| *m == Msg::MatchOver { winner: 2, loser: 1 }).await;

        // When the host leaves, the match survives with a new host.
        drop(a);
        b.until(|m| *m == Msg::PeerLeft { id: 1 }).await;
        b.until(|m| matches!(m, Msg::Room(Some(r)) if r.host == 2 && r.players.len() == 1)).await;

        // Whoever takes the free place gets the free slot, not the one of the player who stayed.
        c.say(Msg::Join { room: list[0].id }).await;
        assert_eq!(c.until(|m| matches!(m, Msg::Load { .. })).await, Msg::Load { map: "sapienza".into(), seed, slot: 0 });
        c.say(Msg::Leave).await;
        b.say(Msg::Leave).await;
        b.until(|m| *m == Msg::Rooms(vec![])).await;
    }
}
