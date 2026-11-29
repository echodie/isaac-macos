# isaac-macos

repentance+ running natively on apple silicon. no wine, no crossover, no
rosetta: the windows exe gets translated to c once at build time and runs on a
thin mac layer. steam, cloud saves, achievements, dailies, workshop mods,
gamepads and online co-op with windows players all just work.

there's no game in here. you build it from your own copy, and everything made
from it stays in `build/`.

fan project, not affiliated with nicalis, edmund mcmillen, valve or epic.

## what you need

- an apple silicon mac on macos 14+
- repentance+ on steam, plus the binding of isaac: rebirth installed in mac
  steam (its play button ends up starting this)
- xcode 26+, then `brew install cmake ninja dotnet` and
  `xcodebuild -downloadComponent MetalToolchain`

## building

1. grab the two sdks, free with an account:
   - steamworks sdk 1.61 from
     [partner.steamgames.com](https://partner.steamgames.com/downloads/list),
     its `sdk` folder goes to `sdk/steamworks`
   - the eos sdk for mac from [dev.epicgames.com](https://dev.epicgames.com/portal),
     its `SDK` folder goes to `sdk/eos`

2. download the windows game at the version the port follows. configure once
   and cmake prints its `download_depot` lines; open `steam://open/console` in
   mac steam and paste them one at a time, ~2 gb:

   ```sh
   cmake -S . -B build -G Ninja
   ```

3. build it, it lands in `~/Applications`:

   ```sh
   cmake -S . -B build -G Ninja
   cmake --build build
   cmake --install build
   ```

4. set rebirth's launch options in steam to this and hit play:

   ```
   "$HOME/Applications/The Binding of Isaac Repentance+.app/Contents/MacOS/The Binding of Isaac Repentance+" %command%
   ```

got a windows install lying around instead of the depots? `-DGAME_FILES=` it.
want your own signing identity? `-DCODESIGN_IDENTITY=`.

## good to know

- saves, settings and the game's log live in
  `~/Library/Application Support/The Binding of Isaac Repentance+`, mods in
  `The Binding of Isaac Repentance+ Mods` right next to it
- the app logs to `~/Library/Logs/The Binding of Isaac Repentance+.log`, plus
  `-prev.log` for the run before. throw those into bug reports
- the port is pinned to one game version, so steam updates don't break a thing.
  a new one means the port catches up first, and the one before stays buildable
  from its tag, like `v1.9.7.19`
- online stutters every half second on wi-fi? that's awdl (airdrop, handoff
  and friends) hopping channels. `sudo ifconfig awdl0 down` until next reboot

## how it works

`tools/prep` lifts every function of the x86 exe to c and checks each
instruction form it uses against unicorn (`-DVERIFY=ON`, then
`cmake --build build --target verify`). it also writes the glue from the game's
steam and eos calls to the mac sdks, and finds what the native code uses from
the exe by its bytes (`src/game/symbols.txt`), so a new game version needs new
patterns only where that code changed, and the build names those. the rest lives
in `src`: the c runs on `runtime` (the guest's cpu, memory and threads) and
`win32`, the bits of windows the game expects done the mac way: cocoa through
glfw, metal through angle, gamecontroller for pads. `bridges` hands the dlls the
game ships to their mac builds (lua, openal soft on coreaudio, curl, steam,
eos), `game` runs a few of the exe's own hot spots natively, its archives and
images, and `app` is the mac app around it all.
