# Versus protocol (v3)

TCP, `TCP_NODELAY`. Every message is a frame:

```
u16 len    // little-endian, number of bytes that follow (type + payload)
u8  type
...payload // little-endian
```

`STATE` payload (`PlayerState`, 101 bytes, then optionally a 678-byte `WirePose`, then the 16-byte `ZRepositoryID` of the item in hand; all-zero = none):

| field     | type      | notes                                                    |
|-----------|-----------|----------------------------------------------------------|
| matrix    | f32 × 16  | Glacier `SMatrix` (XAxis, YAxis, ZAxis, Trans rows)      |
| outfit    | u8 × 16   | `ZRepositoryID` of the outfit kit; all-zero = none        |
| charset   | i32       | outfit charset index                                     |
| variation | i32       | outfit variation index                                   |
| flags     | u8        | bit0 = alive, bit1 = in a loaded scene                   |
| standin   | u64       | entity id of the NPC used as the opponent's stand-in      |
| time      | u32       | sender clock, ms (drives interpolation)                  |

`WirePose`: pelvis offset i16 x 3 (1/4096 m), then 112 body-bone rotations (order: `BodyBones.inc`),
each a smallest-three quaternion in 48 bits, relative to the parent bone.

`NPCS` payload: u32 time, u16 count, then per NPC: u64 entity id, f32 x 3 position, f32 heading,
u8 flags (bit0: a `WirePose` follows, bit1: it is reacting to the sender). Each NPC is sent by the player closest to it, 15 times a second.

| id | name        | dir | payload                                         |
|----|-------------|-----|-------------------------------------------------|
| 1  | HELLO       | c→s | u16 protocol (=3), u8 name_len, name            |
| 2  | WELCOME     | s→c | u32 your_id                                      |
| 3  | STATE       | c→s | PlayerState                                      |
| 4  | PEER_STATE  | s→c | u32 peer_id, PlayerState                         |
| 5  | KILL        | c→s | u32 victim_id (I eliminated victim's stand-in)   |
| 6  | DIED        | s→c | u32 killer_id (you were eliminated)              |
| 7  | MATCH_OVER  | s→c | u32 winner_id, u32 loser_id                      |
| 8  | PEER_LEFT   | s→c | u32 peer_id                                      |
| 9  | PEER_JOINED | s→c | u32 peer_id, u8 name_len, name                   |
| 10 | READY       | c→s | (empty) — a new scene was loaded; I'm alive again |
| 11 | NPCS        | c→s | NPCS payload                                     |
| 12 | PEER_NPCS   | s→c | u32 peer_id, NPCS payload                        |
| 13 | NPC_DOWN    | c→s | u64 entity id, u8 kind (0 woke up, 1 dead, 2 unconscious, 3 hidden)   |
| 14 | PEER_NPC_DOWN | s→c | u32 peer_id, NPC_DOWN payload                  |
| 15 | HELD        | c→s | u32 victim_id, u32 time, f32 x 16 matrix, WirePose (how I hold them) |
| 16 | PEER_HELD   | s→c | u32 holder_id, rest of HELD                     |
| 17 | BODIES      | c→s | ragdolls: u32 time, u8 count, per body u64 id, u8 parts, parts x (f32 x 3 pos, i16 x 4 rot) |
| 18 | PEER_BODIES | s→c | u32 peer_id, BODIES payload                     |
| 20 | CREATE      | c→s | map name                                        |
| 21 | JOIN        | c→s | u32 room_id                                     |
| 22 | LEAVE       | c→s | (empty)                                         |
| 23 | SETMAP      | c→s | map name (room host only)                       |
| 24 | START       | c→s | (empty; room host only)                         |
| 25 | ROOMS       | s→c | u8 n, per room: u32 id, host name, map name, u8 players, u8 max, u8 playing |
| 26 | ROOM        | s→c | empty = not in a room; else u32 id, u32 host_id, map name, u8 playing, u8 n, per player: u32 id, name, u8 in level |
| 27 | LOAD        | s→c | map name, u32 seed, u8 slot: load this level now |
| 28 | GO          | s→c | u8 seconds until the hunt begins                |

Names are u8 length + bytes.

Server rules:
- Clients choose a room (at most 64 rooms, 2 players each). Everything is relayed only within the room.
- START sends LOAD to the room. Once everyone is READY, GO starts a 5 second countdown. Joining a room that is already
  playing sends LOAD to the newcomer.
- The seed is new for every round and never 0; every player in a room has a different slot. The mod shuffles the level's starting
  locations with the seed and takes the entry of its slot (`Starts.h`), so no two players start in the same place.
- KILL is accepted only after the countdown, from a living player about another living player in the same room.
  The victim gets DIED, everyone gets MATCH_OVER.
- Dying to anything else (STATE without the alive flag while in a scene) also loses the round.
- STATE, NPCS, BODIES and HELD are dropped for a client that has fallen behind (32 queued); the rest always arrives.
