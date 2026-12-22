# Third-party notices

bo1-360-nx (Call of Duty: Black Ops for Windows PC, statically recompiled from the Xbox 360 release) is licensed under
the GNU General Public License v3.0 (`LICENSE`). That license covers everything this project wrote: `zm/`, `mp/`,
`common/`, its changes in `sdk/`, `tools/` and the documentation. The port is built on the work of the projects and
libraries below. Their code keeps its own copyright and license notices, and every one of those licenses is
compatible with GPL-3.0.

No game code or data is in this repository. The recompiled code (`zm/generated`, `mp/generated`) and everything read
from the game's files are made on the user's machine from their own copy and are never committed.

## Projects this port is derived from

| Project | Used for | License |
|---|---|---|
| [bo2-360-nx](https://github.com/AlvaroEPena/bo2-360-nx) by AlvaroEPena | The starting point: the approach, its modified ReXGlue SDK (`sdk/`), build and inspection tools | GPL-3.0 |
| [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) v0.10.0 (commit `c94f5eb`) by Tom Clay, with portions from [Xenia](https://xenia.jp) (Ben Vanik and the Xenia contributors) | `sdk/`: code generator, Xbox 360 kernel and runtime, GPU command processing. See `sdk/README.md` for which files are the official release and which are changed | BSD-3-Clause (`sdk/LICENSE`) |
| [LucioXerus/rexglue-sdk](https://github.com/LucioXerus/rexglue-sdk) (commit `6489f23`) | Per-frame vertex buffer residency reset and hot-vertex streaming in `sdk/src/graphics` (marked in the code) | BSD-3-Clause (`sdk/LICENSE`) |
| [LucioXerus/bo1-recomp](https://github.com/LucioXerus/bo1-recomp) | The frame-pacing approach in `zm/src/bo1zm_framerate.cpp` (marked in the code) | MIT |

Parts of `zm/`, `mp/` and `tools/` are derived from GPL-3.0 code, so GPL-3.0 applies to them in any case. The upstream
code in `sdk/` keeps its BSD-3-Clause license (`sdk/LICENSE`).

## Libraries

Libraries used by the SDK and the code generator, fetched from the submodules of ReXGlue SDK v0.10.0
(`tools/fetch_thirdparty.py`):

| Library | License |
|---|---|
| [FFmpeg](https://ffmpeg.org) (libavcodec, libavutil: the WMV3 and VP8 decoders for the game's movies), from `wmarti/FFmpeg` at `0604b464c7cb` | LGPL-2.1-or-later (configured without GPL parts) |
| [libmspack](https://www.cabextract.org.uk/libmspack/) by Stuart Caie (LZX decompression) | LGPL-2.1 |
| [glslang](https://github.com/KhronosGroup/glslang) | BSD-3-Clause and others (see its LICENSE.txt) |
| [SPIRV-Tools](https://github.com/KhronosGroup/SPIRV-Tools) | Apache-2.0 |
| [SPIRV-Headers](https://github.com/KhronosGroup/SPIRV-Headers), [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) | MIT, Apache-2.0 |
| [Vulkan Memory Allocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator) | MIT |
| [fmt](https://github.com/fmtlib/fmt), [spdlog](https://github.com/gabime/spdlog) | MIT |
| [xxHash](https://github.com/Cyan4973/xxHash) | BSD-2-Clause |
| [SIMDe](https://github.com/simd-everywhere/simde) | MIT |
| [toml++](https://github.com/marzer/tomlplusplus) | MIT |
| [Dear ImGui](https://github.com/ocornut/imgui) | MIT |
| [o1heap](https://github.com/pavel-kirienko/o1heap) | MIT |
| [utfcpp](https://github.com/nemtrif/utfcpp) | BSL-1.0 |
| [CLI11](https://github.com/CLIUtils/CLI11) | BSD-3-Clause |
| AES-128 by LuoPeng (`thirdparty/aes_128`) | MIT |

### FFmpeg (LGPL)

These files of the SDK's third-party tree are modified; the modified copies are in `sdk/thirdparty`:

- `FFmpeg/libavcodec/fft_template.c` and `FFmpeg/libavcodec/mdct_template.c`: cache of the permutation and cosine tables
- `FFmpeg/config.h`, plus `FFmpeg/config_switch_aarch64.h`, `FFmpeg/config_bo2zm_wmv3.h` and `FFmpeg/config_bo2zm_vp8.h`
  (new, inherited from bo2-360-nx): the configuration for a build limited to the WMV3 and VP8 decoders
- `ffmpeg-overlay/codec_list.c`: registers the WMV3 and VP8 decoders
- `CMakeLists.txt`: builds the libraries

The rest of FFmpeg and libmspack is the unmodified upstream source at the commits pinned by ReXGlue SDK v0.10.0.

## Trademarks

Call of Duty and Call of Duty: Black Ops are trademarks of Activision Publishing, Inc. Xbox 360 is a trademark of
Microsoft. This project is not affiliated with or endorsed by either of them.
