## Welcome
This is my first c++ project. I've started this to learn c++ and improve my
graphics programming skills. It started on OpenGL and now renders with Metal on
macOS and with Vulkan on Linux and Windows, both ray traced.

Feel free to comment on what you don't like or like, and I'll try to improve.

Currently, been working on it in and out for ~5 months when I find free time.

## The Game
The game is basically a clone of Minecraft classic but with infinite worlds and
ray traced lighting. 
![screenshot3.png](screenshot3.png)
![screenshot2.png](screenshot2.png)

## Current Features

- Infinite world generation
- Threaded chunk generation
- Placing blocks
- Breaking blocks
- Transparency sorting
- Water Animation using texture change
- Collision system
- "Physics"
- Sneaking using shift
- F11 for fullscreen
- Metal renderer with hardware ray tracing (one BLAS per chunk mesh, TLAS rebuilt when meshes change)
- Vulkan renderer that traces rays through an octree of blocks in compute shaders, without ray tracing hardware
- Shadow cascades mode (default, Metal and Vulkan): rasterised G-buffer + 4 cascaded sun shadow maps, light from glowstone, lava and other glowing blocks, no ray tracing
- Hybrid mode: rasterised G-buffer + ray traced sun shadows, ambient occlusion and water reflections
- Path tracing mode (Metal only): multi-bounce global illumination, emissive blocks, refractive water volumes, progressive accumulation
- MetalFX temporal denoiser + upscaler for the path tracer while moving, with auto exposure
- F6 shadow cascades, F7 hybrid ray tracing, F8 path tracing (Metal only); F9 summons Herobrine for testing
- Day/night cycle with sun, moon and stars (20 minutes per day, see Commands)
- Beta-style terrain for new worlds (main menu → New World): 3D noise hills, cliffs and overhangs, sea level 64 with sand and gravel beaches, deserts, plains, forests, rainforests, snowy taiga and tundra, winding caves with lava at the bottom, ores, oak/birch/pine trees, flowers and pumpkins. Seeded (`/seed`), so the same seed gives the same world. Older saves keep their classic terrain
- Distant terrain (LOD, like Distant Horizons) in the shadow cascades and hybrid modes: coarse terrain in three levels of detail from the view distance out to 64 chunks (about 1.5 km), built in the background from the generator and from the real blocks of chunks you have seen (kept in `save/lod.bin`). `/fog near` brings back the old fog at the view distance without it, `/fog far` turns it on again
- Tree generation
- Swimming
- In-water post-processing effect
- Ray traced light from glowstone, lava and jack-o'-lanterns (both modes), dark caves
- First person arm / held block with swing, switch and walking animations
- Deferred Rendering
- Survival by default (`/gamemode creative` for creative), in the spirit of the old Alpha/Beta games:
  - Tools of wood, stone, iron, gold and diamond (pickaxe, axe, shovel, sword) that mine faster, are needed to harvest stone and ores, and wear out
  - Broken blocks drop as items that you pick up by walking over them
  - Inventory (E) with 2x2 crafting, crafting table (3x3) and furnace (smelting with coal or wood); shift-click moves stacks
  - Food heals (apples from leaves, pork, beef, cooked in the furnace); health doesn't come back by itself
  - Mobs: pigs, cows and sheep on grass; zombies, skeletons (arrows), spiders and creepers (explosions) at night and in caves. Zombies and skeletons burn in daylight. All models and skins are original (`scripts/make_mobs.py`)
- Creative Menu with every block and item (scroll with the mouse wheel)
- Saving and loading
- Custom Meshes (e.g) Flowers

![screenshot.png](screenshot.png)

## Download and Play

Get the file for your system from the [latest release](https://github.com/Metinis/CraftMine/releases/latest):

- **Windows**: `CraftMine-windows.zip`. Unzip it anywhere and run `CraftMine/CraftMine.exe`.
- **macOS** (Apple silicon, macOS 15+): `CraftMine-macos.zip`. Unzip it and move `CraftMine.app` to Applications. The app isn't signed by an Apple developer account, so the first time right-click it and choose **Open**, then **Open** again.
- **Linux**: `CraftMine-linux.tar.gz`. Unpack it and run `CraftMine/CraftMine` (needs Vulkan).

The game checks for a newer version when it starts. The main menu then offers **Update and Restart**, which downloads it, replaces the game and starts the new version. Different versions can't play together, so everyone updates before joining.

Saves are kept apart from the game, so updates never touch them: `%APPDATA%\CraftMine` on Windows, `~/Library/Application Support/CraftMine` on macOS and `~/.local/share/CraftMine` on Linux.

### Releasing a new version

Push a tag with a higher number than the last release:

```
git tag v0.5
git push origin v0.5
```

The Release workflow (`.github/workflows/release.yml`) builds all three systems with `-DCRAFTMINE_RELEASE=ON -DCRAFTMINE_VERSION=v0.5` and publishes the release. Players get it on their next start. To try the package locally: `scripts/package.sh <build folder> v0.5 dist`.

## Building

| System | Renderer | Needed |
|---|---|---|
| macOS 26+ | Metal | Apple M1 or newer (M3 and newer have hardware accelerated ray tracing), Xcode with the Metal toolchain |
| Linux | Vulkan | Graphics card and driver with Vulkan 1.3, CMake 3.22+, a C++17 compiler |
| Windows 10+ | Vulkan | Graphics card and driver with Vulkan 1.3, CMake 3.22+, Visual Studio 2022 with C++ |

Vulkan 1.3 works on roughly GeForce GTX 900, Radeon RX 400, Intel Skylake graphics and newer. Vulkan libraries and,
if none is installed, the shader compiler are downloaded by CMake; the Vulkan SDK isn't needed.

macOS and Linux:

```
./build-run.sh            # build + run (--help lists the options)
./build-run.sh --time=night --freeze-time   # start at night, with the clock stopped
```

Packages for Ubuntu and Debian:

```
sudo apt install cmake g++ glslang-tools libwayland-dev wayland-protocols libxkbcommon-dev xorg-dev
```

Windows, in PowerShell:

```
.\build-run.ps1
```

or manually, on every system (the game has to run from the `build` folder):

```
cmake -B build
cmake --build build --config RelWithDebInfo
cd build && ./CraftMine
```

### Renderers

Metal is used where it is supported, Vulkan everywhere else. `CRAFTMINE_RENDERER=vulkan` forces Vulkan on macOS
(through MoltenVK, which is built in if the Vulkan SDK is installed: `./build-run.sh --vulkan`).

Both are behind the interface in `src/Render/Backend.h`:
- `src/Render/Metal` with the shaders in `resources/metal`, compiled into `build/shaders.metallib`
- `src/Render/Vulkan` with the shaders in `resources/vulkan`, compiled into `build/shaders`. The octree is built in
  `src/Render/VoxelOctree.cpp` and traversed in `resources/vulkan/octree.glsl`.

`cmake -B build -DCRAFTMINE_TESTS=ON` also builds `OctreeTest`, which compares the octree with the block meshes.

Water waves are simulated with an FFT on the GPU (`resources/metal/Waves.metal`, `resources/vulkan/waves_*.comp`). Height, length and wind direction are the `kWave...` / `kWindDirection` constants in `src/Render/WaveSpectrum.cpp`.

Color and brightness of light emitting blocks are in `BlockLights::radiance` (`src/Render/BlockLights.cpp`), the darkness of caves in `skyAmbient` (`resources/metal/Lights.h` and `resources/vulkan/common.glsl`).

Debug options (environment variables):
- `CRAFTMINE_RENDERER=metal|vulkan` picks the renderer, `CRAFTMINE_GPU=<number>` the graphics card for Vulkan (they are listed at startup)
- `CRAFTMINE_RENDER_MODE=hybrid` or `pathtrace` (Metal) starts in that mode instead of the shadow cascades
- `CRAFTMINE_SCREENSHOT=out.png` (optionally `CRAFTMINE_SCREENSHOT_FRAME=600`) saves the rendered scene to a PNG
- `MTL_DEBUG_LAYER=1 MTL_SHADER_VALIDATION=1` enables Metal API / shader validation, `CRAFTMINE_VALIDATE=1` Vulkan's (if its validation layers are installed)
- `CRAFTMINE_STATS=1` (or F3 in game) prints FPS, draw calls, mesh uploads, ray tracing scene builds, CPU times and GPU time per pass every second
- `CRAFTMINE_WINDOWED=1` starts in a window instead of fullscreen (F11 toggles in game)
- `CRAFTMINE_BENCH=1` flies the camera forward while turning (repeatable performance test)
- `CRAFTMINE_NOVSYNC=1` uncaps the frame rate (with V-Sync the GPU clocks down, which hides real costs)

## Commands

Press T or / to open the chat, also in singleplayer:

- `/time` shows the time: 0 = sunrise, 6000 = noon, 12000 = sunset, 18000 = midnight
- `/time set <day|noon|sunset|night|midnight|sunrise|0-24000>`, or just `/day` and `/night`
- `/time add <n>`, `/time stop`, `/time start`
- `/gamemode <survival|creative>`, `/give [player] <item> [count]`, `/summon <pig|cow|sheep|zombie|skeleton|spider|creeper> [count]`

The time is saved with the world (`save/time.bin`). `--time=...` and `--freeze-time` do the same at launch.
Guests share the time of their host, who alone can change it. On craftmine-server every player has their own time. The light for each time
of day is in `DayCycle::light` (`src/WorldGen/DayCycle.cpp`).

## Multiplayer

The game starts with a menu. In *Multiplayer*:

- **Host & Play** opens your singleplayer world to others while you play. With Steam, friends join without
  addresses or port forwarding; *Local network* lets others join by IP on port 25565. A running singleplayer
  game can be opened too: Esc, *Open to Friends*. Up to 8 players, and the game ends when the host leaves.
- **Join Friend** lists Steam friends who are hosting, and invites.
- **Join by IP** joins a host on the local network or a [craftmine-server](https://github.com/cmyui/craftmine-server)
  (Rust; chat and combat need its `phase-4` branch, the world isn't saved):

```
git clone -b phase-4 https://github.com/cmyui/craftmine-server && cd craftmine-server && cargo run --release
./build-run.sh --name=Bob --server=192.168.1.5
```

- Names are 1-16 characters and must be unique in a game.
- T opens the chat, Enter sends, Escape cancels. Left click attacks the player under the crosshair. Esc opens the game menu.
- Everything that guests build is saved in the host's world. Nothing is written to the save of a guest.
- `--singleplayer`, `--host` (local network) and `--server=<IP>` skip the menu.

### Steam

Every player needs Steam running, with their own account. The Steamworks SDK is downloaded by CMake, or set
`-DSTEAM_SDK_DIR=<sdk>` to use your own copy; `./build-run.sh --no-steam` builds without it.

The game uses Valve's test app ID 480, so Steam shows "Spacewar" as the game, and accepting an invite only works
while CraftMine is running. A release needs its own ID: `-DCRAFTMINE_STEAM_APP_ID=<id>`.

The host is `src/Network/HostServer.cpp`, the Steam part `src/Network/SteamNetwork.cpp`.

## Known Issues

- Sometimes the tree leaves don't get added until chunk is updated
- Sneaking on chunk edges may not work properly all the time

## Features to implement

- Water shader
- Ores
- Caves
- Day/night cycle
- Clouds
- Slabs

Feel free to leave more suggestions (please be reasonable)

## Credits

- Multiplayer: [cmyui](https://github.com/cmyui)
- Font (`resources/fonts/default.ttf`): Liberation Mono
- Sky (`resources/texture/sky.jpg`): cropped and color graded from [Kloofendal 48d Partly Cloudy (Pure Sky)](https://polyhaven.com/a/kloofendal_48d_partly_cloudy_puresky) by Poly Haven, CC0
- Pistol and arms (`resources/models/fps_pistol_animations.glb`): ["FPS pistol animations"](https://sketchfab.com/3d-models/fps-pistol-animations-0d7a343dcb6f401197a73c91aee93f6d) by [Cransh](https://sketchfab.com/ccransh), [CC BY 4.0](http://creativecommons.org/licenses/by/4.0/). Used as is; the game shrinks its textures when loading
