# hatmen

A 1v1 multiplayer mod for HITMAN World of Assassination on **Windows, macOS and Linux**. Your opponent hides among the
guests of the same mission. Eliminate them before they find you; dying to anything else also loses the round.

## Features
- **Live opponent:** you see their outfit, movements and the item in their hand.
- **Shared crowd:** NPCs, knock-outs, kills and dragged bodies match in both games.
- **Player takedowns:** grab your opponent and they see "SOMEONE HAS YOU!".
- **Your crimes are yours:** witnesses only go after the player who did it.
- **In-game menu:** host, join, pick a map and start new rounds.
- **Six maps:** Paris, Sapienza, Marrakesh, Bangkok, Colorado and Hokkaido (you need to own the map).
- **Equal start:** a silenced pistol, a fiber wire and a coin each.

## Install
You need game version **3.300.1**. Close the game first. To update, install again; your settings stay.

### Windows (Steam or Epic)
Download and double-click [Install.bat](https://github.com/xerneas3318/hatmen/releases/latest/download/Install.bat)
(if Windows warns you: *More info*, then *Run anyway*). Or paste this into PowerShell:

```powershell
irm https://raw.githubusercontent.com/xerneas3318/hatmen/main/install.ps1 | iex
```

It offers to join the shared server's network; say no if you host your own matches. Then start the game as usual.

**Remove:** delete `dinput8.dll` from the game's `Retail` folder. This turns off all ZHMModSDK mods.

### macOS (Steam, M1 or newer, macOS 15.4 or newer)
1. Install the Mac version of HITMAN from Steam and start it once.
2. Paste this into Terminal:

   ```bash
   curl -fsSL https://raw.githubusercontent.com/xerneas3318/hatmen/main/install-mac.sh | bash
   ```
3. Start the game with **Play hatmen**, in the `Applications` folder inside your home folder. Started from Steam, the game runs without the mod.

**Remove:** delete `~/Applications/Play hatmen.command` and `~/Library/Application Support/hatmen`.

### Linux (Steam with Proton)
1. Extract [ZHMModSDK 4.2.1](https://github.com/OrfeasZ/ZHMModSDK/releases/tag/v4.2.1) and the `mods` folder from
   [hatmen.zip](https://github.com/xerneas3318/hatmen/releases/latest/download/hatmen.zip) into the game's `Retail` folder.
2. Add the line `[versus]` to `Retail/mods.ini`.
3. Set the game's launch options to `WINEDLLOVERRIDES="dinput8=n,b" %command%`.

## Play
1. Press **F5** in the game (**fn + F5** on a Mac laptop).
2. One player presses **Host on this PC** (or **Mac**). The other enters that computer's address and presses **Connect**.
3. One player presses **Create match**, the other **Join**. The creator then presses **Start**, and later **Start a new round**.

The host must be reachable on TCP port 7777: same home network, a shared Tailscale network or a forwarded port. The
connection has no encryption or password of its own, so play with people you trust. While using mods, playing through
[Peacock](https://thepeacockproject.org) instead of the official servers is recommended.

**Tips:** tap the takedown key to finish a grab faster. Guards suspect whoever stands next to a body, in both games.

## Build
For the Windows mod, on Linux: install clang-cl, lld, CMake, Ninja, Rust (`x86_64-pc-windows-msvc`) and an
[xwin](https://github.com/Jake-Shadle/xwin) splat in `~/.local/share/xwin/splat`. Put ZHMModSDK's `DevPkg-ZHMModSDK.zip` in `mods/sdk` and
[DirectX-Headers](https://github.com/microsoft/DirectX-Headers) in `mods/third_party/DirectX-Headers`, then run
`scripts/build-mod.sh Versus`. The mod is in `mods/Versus`, the server in `versus/server`, the protocol in `versus/PROTOCOL.md`.
