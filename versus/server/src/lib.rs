//! Versus wire protocol (see ../PROTOCOL.md).

pub mod server;

use tokio::io::{AsyncRead, AsyncReadExt, AsyncWrite, AsyncWriteExt};

pub const PROTOCOL_VERSION: u16 = 3;
/// Fixed part of a STATE; an opaque skeleton pose may follow (`tail`).
pub const STATE_LEN: usize = 64 + 16 + 4 + 4 + 1 + 8 + 4;
pub const MAX_FRAME: usize = 60_000;

pub const FLAG_ALIVE: u8 = 1;
pub const FLAG_IN_SCENE: u8 = 2;

#[derive(Clone, Debug, PartialEq)]
pub struct PlayerState {
    pub matrix: [f32; 16],
    pub outfit: [u8; 16],
    pub charset: i32,
    pub variation: i32,
    pub flags: u8,
    /// Entity id of the NPC this player uses as the opponent's stand-in (0 = none).
    pub standin: u64,
    /// Sender clock, milliseconds.
    pub time: u32,
    /// Skeleton pose, relayed untouched.
    pub tail: Vec<u8>,
}

impl Default for PlayerState {
    fn default() -> Self {
        let mut matrix = [0.0; 16];
        matrix[0] = 1.0;
        matrix[5] = 1.0;
        matrix[10] = 1.0;
        matrix[15] = 1.0;
        Self { matrix, outfit: [0; 16], charset: 0, variation: 0, flags: 0, standin: 0, time: 0, tail: Vec::new() }
    }
}

impl PlayerState {
    pub fn position(&self) -> [f32; 3] {
        [self.matrix[12], self.matrix[13], self.matrix[14]]
    }

    pub fn encode(&self, out: &mut Vec<u8>) {
        for f in self.matrix {
            out.extend_from_slice(&f.to_le_bytes());
        }
        out.extend_from_slice(&self.outfit);
        out.extend_from_slice(&self.charset.to_le_bytes());
        out.extend_from_slice(&self.variation.to_le_bytes());
        out.push(self.flags);
        out.extend_from_slice(&self.standin.to_le_bytes());
        out.extend_from_slice(&self.time.to_le_bytes());
        out.extend_from_slice(&self.tail);
    }

    pub fn decode(b: &[u8]) -> Option<Self> {
        if b.len() < STATE_LEN {
            return None;
        }
        let mut matrix = [0.0; 16];
        for (i, m) in matrix.iter_mut().enumerate() {
            *m = f32::from_le_bytes(b[i * 4..i * 4 + 4].try_into().ok()?);
        }
        let mut outfit = [0; 16];
        outfit.copy_from_slice(&b[64..80]);
        Some(Self {
            matrix,
            outfit,
            charset: i32::from_le_bytes(b[80..84].try_into().ok()?),
            variation: i32::from_le_bytes(b[84..88].try_into().ok()?),
            flags: b[88],
            standin: u64::from_le_bytes(b[89..97].try_into().ok()?),
            time: u32::from_le_bytes(b[97..101].try_into().ok()?),
            tail: b[STATE_LEN..].to_vec(),
        })
    }
}

#[derive(Clone, Debug, PartialEq)]
pub enum Msg {
    Hello { protocol: u16, name: String },
    Welcome { id: u32 },
    State(PlayerState),
    PeerState { id: u32, state: PlayerState },
    Kill { victim: u32 },
    Died { killer: u32 },
    MatchOver { winner: u32, loser: u32 },
    PeerLeft { id: u32 },
    PeerJoined { id: u32, name: String },
    Ready,
    /// NPC positions and poses (opaque to the server).
    Npcs(Vec<u8>),
    PeerNpcs { id: u32, data: Vec<u8> },
    /// An NPC was killed or knocked out: u64 entity id, u8 kind.
    NpcDown(Vec<u8>),
    PeerNpcDown { id: u32, data: Vec<u8> },
    /// "I have hold of you": u32 victim, then how the victim is being held (opaque).
    Held { to: u32, data: Vec<u8> },
    PeerHeld { from: u32, data: Vec<u8> },
    /// Ragdolls (dead or unconscious NPCs) the sender is moving; opaque.
    Bodies(Vec<u8>),
    PeerBodies { id: u32, data: Vec<u8> },
    /// Matches. `map` is a short key both mods know, e.g. "paris".
    Create { map: String },
    Join { room: u32 },
    Leave,
    SetMap { map: String },
    Start,
    Rooms(Vec<RoomInfo>),
    Room(Option<RoomState>),
    /// `seed` is the round's and `slot` the player's own: together they choose different starting places.
    Load { map: String, seed: u32, slot: u8 },
    /// Everyone is in the level; eliminations count after this many seconds.
    Go { seconds: u8 },
}

#[derive(Clone, Debug, PartialEq)]
pub struct RoomInfo {
    pub id: u32,
    pub host: String,
    pub map: String,
    pub players: u8,
    pub max: u8,
    pub playing: bool,
}

#[derive(Clone, Debug, PartialEq)]
pub struct RoomState {
    pub id: u32,
    pub host: u32,
    pub map: String,
    pub playing: bool,
    /// (id, name, is in the level)
    pub players: Vec<(u32, String, bool)>,
}

struct Reader<'a>(&'a [u8]);
impl Reader<'_> {
    fn u8(&mut self) -> Option<u8> {
        let (&v, rest) = self.0.split_first()?;
        self.0 = rest;
        Some(v)
    }
    fn u32(&mut self) -> Option<u32> {
        let v = u32_at(self.0, 0)?;
        self.0 = &self.0[4..];
        Some(v)
    }
    fn name(&mut self) -> Option<String> {
        let s = get_name(self.0)?;
        self.0 = &self.0[1 + self.0[0] as usize..];
        Some(s)
    }
}

fn put_name(out: &mut Vec<u8>, name: &str) {
    let mut n = name.len().min(64);
    while !name.is_char_boundary(n) {
        n -= 1;
    }
    let bytes = &name.as_bytes()[..n];
    out.push(bytes.len() as u8);
    out.extend_from_slice(bytes);
}

fn get_name(b: &[u8]) -> Option<String> {
    let n = *b.first()? as usize;
    Some(String::from_utf8_lossy(b.get(1..1 + n)?).into_owned())
}

fn u32_at(b: &[u8], at: usize) -> Option<u32> {
    Some(u32::from_le_bytes(b.get(at..at + 4)?.try_into().ok()?))
}

impl Msg {
    pub fn encode(&self) -> Vec<u8> {
        let mut p = Vec::with_capacity(96);
        let ty: u8 = match self {
            Msg::Hello { protocol, name } => {
                p.extend_from_slice(&protocol.to_le_bytes());
                put_name(&mut p, name);
                1
            }
            Msg::Welcome { id } => {
                p.extend_from_slice(&id.to_le_bytes());
                2
            }
            Msg::State(s) => {
                s.encode(&mut p);
                3
            }
            Msg::PeerState { id, state } => {
                p.extend_from_slice(&id.to_le_bytes());
                state.encode(&mut p);
                4
            }
            Msg::Kill { victim } => {
                p.extend_from_slice(&victim.to_le_bytes());
                5
            }
            Msg::Died { killer } => {
                p.extend_from_slice(&killer.to_le_bytes());
                6
            }
            Msg::MatchOver { winner, loser } => {
                p.extend_from_slice(&winner.to_le_bytes());
                p.extend_from_slice(&loser.to_le_bytes());
                7
            }
            Msg::PeerLeft { id } => {
                p.extend_from_slice(&id.to_le_bytes());
                8
            }
            Msg::PeerJoined { id, name } => {
                p.extend_from_slice(&id.to_le_bytes());
                put_name(&mut p, name);
                9
            }
            Msg::Ready => 10,
            Msg::Npcs(d) => {
                p.extend_from_slice(d);
                11
            }
            Msg::PeerNpcs { id, data } => {
                p.extend_from_slice(&id.to_le_bytes());
                p.extend_from_slice(data);
                12
            }
            Msg::Held { to, data } => {
                p.extend_from_slice(&to.to_le_bytes());
                p.extend_from_slice(data);
                15
            }
            Msg::PeerHeld { from, data } => {
                p.extend_from_slice(&from.to_le_bytes());
                p.extend_from_slice(data);
                16
            }
            Msg::Bodies(d) => {
                p.extend_from_slice(d);
                17
            }
            Msg::PeerBodies { id, data } => {
                p.extend_from_slice(&id.to_le_bytes());
                p.extend_from_slice(data);
                18
            }
            Msg::Create { map } => {
                put_name(&mut p, map);
                20
            }
            Msg::Join { room } => {
                p.extend_from_slice(&room.to_le_bytes());
                21
            }
            Msg::Leave => 22,
            Msg::SetMap { map } => {
                put_name(&mut p, map);
                23
            }
            Msg::Start => 24,
            Msg::Rooms(rooms) => {
                p.push(rooms.len() as u8);
                for r in rooms {
                    p.extend_from_slice(&r.id.to_le_bytes());
                    put_name(&mut p, &r.host);
                    put_name(&mut p, &r.map);
                    p.extend_from_slice(&[r.players, r.max, r.playing as u8]);
                }
                25
            }
            Msg::Room(room) => {
                if let Some(r) = room {
                    p.extend_from_slice(&r.id.to_le_bytes());
                    p.extend_from_slice(&r.host.to_le_bytes());
                    put_name(&mut p, &r.map);
                    p.extend_from_slice(&[r.playing as u8, r.players.len() as u8]);
                    for (id, name, ready) in &r.players {
                        p.extend_from_slice(&id.to_le_bytes());
                        put_name(&mut p, name);
                        p.push(*ready as u8);
                    }
                }
                26
            }
            Msg::Load { map, seed, slot } => {
                put_name(&mut p, map);
                p.extend_from_slice(&seed.to_le_bytes());
                p.push(*slot);
                27
            }
            Msg::Go { seconds } => {
                p.push(*seconds);
                28
            }
            Msg::NpcDown(d) => {
                p.extend_from_slice(d);
                13
            }
            Msg::PeerNpcDown { id, data } => {
                p.extend_from_slice(&id.to_le_bytes());
                p.extend_from_slice(data);
                14
            }
        };
        let mut frame = Vec::with_capacity(p.len() + 3);
        frame.extend_from_slice(&((p.len() + 1) as u16).to_le_bytes());
        frame.push(ty);
        frame.extend_from_slice(&p);
        frame
    }

    /// Decode a frame body (type byte + payload).
    pub fn decode(body: &[u8]) -> Option<Msg> {
        let (&ty, b) = body.split_first()?;
        Some(match ty {
            1 => Msg::Hello {
                protocol: u16::from_le_bytes(b.get(0..2)?.try_into().ok()?),
                name: get_name(b.get(2..)?)?,
            },
            2 => Msg::Welcome { id: u32_at(b, 0)? },
            3 => Msg::State(PlayerState::decode(b)?),
            4 => Msg::PeerState { id: u32_at(b, 0)?, state: PlayerState::decode(b.get(4..)?)? },
            5 => Msg::Kill { victim: u32_at(b, 0)? },
            6 => Msg::Died { killer: u32_at(b, 0)? },
            7 => Msg::MatchOver { winner: u32_at(b, 0)?, loser: u32_at(b, 4)? },
            8 => Msg::PeerLeft { id: u32_at(b, 0)? },
            9 => Msg::PeerJoined { id: u32_at(b, 0)?, name: get_name(b.get(4..)?)? },
            10 => Msg::Ready,
            11 => Msg::Npcs(b.to_vec()),
            12 => Msg::PeerNpcs { id: u32_at(b, 0)?, data: b.get(4..)?.to_vec() },
            13 => Msg::NpcDown(b.to_vec()),
            15 => Msg::Held { to: u32_at(b, 0)?, data: b.get(4..)?.to_vec() },
            16 => Msg::PeerHeld { from: u32_at(b, 0)?, data: b.get(4..)?.to_vec() },
            17 => Msg::Bodies(b.to_vec()),
            18 => Msg::PeerBodies { id: u32_at(b, 0)?, data: b.get(4..)?.to_vec() },
            20 => Msg::Create { map: get_name(b)? },
            21 => Msg::Join { room: u32_at(b, 0)? },
            22 => Msg::Leave,
            23 => Msg::SetMap { map: get_name(b)? },
            24 => Msg::Start,
            25 => {
                let mut r = Reader(b);
                let n = r.u8()?;
                let mut rooms = Vec::new();
                for _ in 0..n {
                    rooms.push(RoomInfo {
                        id: r.u32()?,
                        host: r.name()?,
                        map: r.name()?,
                        players: r.u8()?,
                        max: r.u8()?,
                        playing: r.u8()? != 0,
                    });
                }
                Msg::Rooms(rooms)
            }
            26 if b.is_empty() => Msg::Room(None),
            26 => {
                let mut r = Reader(b);
                let (id, host, map, playing, n) = (r.u32()?, r.u32()?, r.name()?, r.u8()? != 0, r.u8()?);
                let mut players = Vec::new();
                for _ in 0..n {
                    players.push((r.u32()?, r.name()?, r.u8()? != 0));
                }
                Msg::Room(Some(RoomState { id, host, map, playing, players }))
            }
            27 => {
                let mut r = Reader(b);
                Msg::Load { map: r.name()?, seed: r.u32()?, slot: r.u8()? }
            }
            28 => Msg::Go { seconds: *b.first()? },
            14 => Msg::PeerNpcDown { id: u32_at(b, 0)?, data: b.get(4..)?.to_vec() },
            _ => return None,
        })
    }
}

/// Read one frame. Ok(None) on clean EOF; Err on I/O error or oversize frame.
pub async fn read_msg<R: AsyncRead + Unpin>(r: &mut R) -> std::io::Result<Option<Option<Msg>>> {
    let mut len = [0u8; 2];
    match r.read_exact(&mut len).await {
        Ok(_) => {}
        Err(e) if e.kind() == std::io::ErrorKind::UnexpectedEof => return Ok(None),
        Err(e) => return Err(e),
    }
    let len = u16::from_le_bytes(len) as usize;
    if len == 0 || len > MAX_FRAME {
        return Err(std::io::Error::new(std::io::ErrorKind::InvalidData, "bad frame length"));
    }
    let mut body = vec![0u8; len];
    r.read_exact(&mut body).await?;
    Ok(Some(Msg::decode(&body)))
}

pub async fn write_msg<W: AsyncWrite + Unpin>(w: &mut W, m: &Msg) -> std::io::Result<()> {
    w.write_all(&m.encode()).await
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn roundtrip_all() {
        let mut s = PlayerState::default();
        s.matrix[12] = 1.5;
        s.outfit[3] = 7;
        s.charset = 2;
        s.variation = -1;
        s.flags = FLAG_ALIVE | FLAG_IN_SCENE;
        s.standin = 0x1122334455667788;
        s.time = 77;
        s.tail = vec![5; 678];
        let msgs = [
            Msg::Hello { protocol: 1, name: "agent".into() },
            Msg::Welcome { id: 9 },
            Msg::State(s.clone()),
            Msg::PeerState { id: 4, state: s.clone() },
            Msg::Kill { victim: 2 },
            Msg::Died { killer: 1 },
            Msg::MatchOver { winner: 1, loser: 2 },
            Msg::PeerLeft { id: 3 },
            Msg::PeerJoined { id: 3, name: "x".into() },
            Msg::Ready,
            Msg::Npcs(vec![1, 2, 3]),
            Msg::PeerNpcs { id: 1, data: vec![4; 30_000] },
            Msg::Held { to: 3, data: vec![1; 700] },
            Msg::PeerHeld { from: 4, data: vec![2; 700] },
            Msg::Bodies(vec![3; 400]),
            Msg::PeerBodies { id: 2, data: vec![4; 400] },
            Msg::Create { map: "paris".into() },
            Msg::Join { room: 5 },
            Msg::Leave,
            Msg::SetMap { map: "sapienza".into() },
            Msg::Start,
            Msg::Rooms(vec![RoomInfo { id: 1, host: "a".into(), map: "paris".into(), players: 1, max: 2, playing: true }; 2]),
            Msg::Rooms(vec![]),
            Msg::Room(None),
            Msg::Room(Some(RoomState { id: 1, host: 2, map: "m".into(), playing: false, players: vec![(2, "a".into(), true), (3, "".into(), false)] })),
            Msg::Load { map: "x".into(), seed: 0x12345678, slot: 1 },
            Msg::Go { seconds: 5 },
            Msg::NpcDown(vec![9; 9]),
            Msg::PeerNpcDown { id: 2, data: vec![9; 9] },
        ];
        for m in msgs {
            let f = m.encode();
            let len = u16::from_le_bytes([f[0], f[1]]) as usize;
            assert_eq!(len, f.len() - 2);
            assert_eq!(Msg::decode(&f[2..]), Some(m));
        }
        assert_eq!(Msg::State(s).encode().len(), 2 + 1 + STATE_LEN + 678);
    }
}
