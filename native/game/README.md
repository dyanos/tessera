# Games with Tessera

Run these PowerShell commands from the repository root with a Release build
of Tessera, CMake 3.24+ and Visual Studio with x64 C++ tools. The first
configure downloads raylib 5.5 and raygui 4.0 and verifies both archives.
The module is optional and builds independently of the compiler.

~~~powershell
cmake -S native/game -B build-llvm23/game -A x64
cmake --build build-llvm23/game --config Release --parallel
$out = "build-llvm23/game/Release"
x64/Release/tess.exe --run examples/orbit_catch.t --link-lib "$out/TesseraGame.dll"
~~~

Catch the gold orbs with A/D or the arrow keys. Drag the speed slider to
adjust difficulty. Three misses end the game. Click Restart or press R to
reset. Escape closes the window. For a bounded run append -- 150 to the
JIT command or pass 150 as the first argument to the executable.

## Build an executable and run the smoke test

~~~powershell
$out = "build-llvm23/game/Release"
x64/Release/tess.exe examples/orbit_catch.t --link-lib "$out/TesseraGame.lib" -o "$out/orbit.exe"
Copy-Item x64/Release/zstd.dll $out -Force
& "$out/orbit.exe" 150
x64/Release/tess.exe --run native/game/smoke.t --link-lib "$out/TesseraGame.dll" -- build-llvm23/game/_deps/raylib-src/examples/audio/resources/coin.wav
~~~

Keep TesseraGame.dll, System.Native.dll and zstd.dll beside orbit.exe.
The smoke test requires a graphical desktop. With a WAV path it also
requires an audio device and checks loading, then calls playback and
immediately releases the sound. Omit the path and separator to allow a
machine with no audio device.

## API conventions

Import individual modules as in [Orbit Catch](../../examples/orbit_catch.t)
and [smoke.t](smoke.t). The linked declarations below give the signatures.
Use one window on the main thread. Status and input functions return Int
with zero for false and nonzero for true.

- [std.window](../../lib/std/window.csec) opens the window with a target FPS.
  Poll windowShouldClose once per frame, pair beginFrame and endFrame, then
  call windowClose on exit. frameSeconds gives the previous frame duration.
- [std.graphics](../../lib/std/graphics.csec) uses opaque RGB integers
  (red * 65536 + green * 256 + blue) and pixel coordinates from the top
  left. Pass camera position and target to begin3D, draw cubes and call
  end3D before returning to 2D. The camera is Y-up with a 45-degree field of view.
- [std.input](../../lib/std/input.csec) uses raylib key and button codes.
  Left and right are 263 and 262. Mouse button 0 is left.
- [std.gui](../../lib/std/gui.csec) draws widgets each frame. The first four
  arguments are x, y, width and height. Assign the slider result back to
  the current value. Use a minimum below the maximum.
- [std.audio](../../lib/std/audio.csec) provides 32 sound slots numbered
  0 through 31. Call audioOpen before soundLoad. A successful load replaces
  that slot. Use soundPlay, soundFree and finally audioClose to release
  any remaining sounds.
