# Building REform

Only Windows is supported.

## What you need

- Visual Studio 2022 Build Tools with "Desktop development with C++" and a Windows 11 SDK
- LLVM with `clang-cl` (tested with 23.1.4)
- CMake (tested with 4.2.3) and Ninja (tested with 1.13.2)
- Git, and about 10 GB of free space

## The game program

In an "x64 Native Tools Command Prompt for VS 2022", with LLVM, CMake and Ninja in the `PATH`:

```bat
git clone --recursive https://github.com/zAhmaDz/REform.git
cd REform
cmake -S . -B out -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DENABLE_DISCORD_RPC=OFF -DENABLE_UPDATER=OFF -DHAVE_ENDIAN_H=0
ninja -C out shadps4
```

The result is `out\shadps4.exe`. The launcher expects it under the name `Deformers.exe`.

## The launcher

It needs nothing but the compiler that is part of Windows:

```bat
mkdir dist
launcher\build.cmd "%CD%\dist"
```

## Putting it together

```
Deformers.exe           out\shadps4.exe, renamed
DeformersLauncher.exe
amd_fidelityfx_vk.dll   for FSR: PrebuiltSignedDLL in AMD's FidelityFX SDK 1.1.4
```

Start the launcher, and press **SET UP** to unpack your own game packages.

## Making a release

The launcher looks at the newest release of this repository. For it to work:

- Raise `AssemblyVersion` in `launcher/Updater.cs`, and use the same number for the tag, like `v1.2.0`.
- Attach the zip as `REform-windows-x64.zip`, with everything in a folder `REform`. It must not have a `game` or `user` folder.

## NVIDIA DLSS

The program works without it. To have DLSS as well, build the small library in `dlss_bridge`:

1. Get the [DLSS SDK](https://github.com/NVIDIA/DLSS) and put its headers in `include` and the static library `nvsdk_ngx_d.lib` in `lib` of one folder.
2. Add `-DDLSS_SDK_DIR=C:/path/to/that/folder` to the `cmake` command above, and run `ninja -C out reform_dlss`.
3. Put `out\reform_dlss.dll` and NVIDIA's `nvngx_dlss.dll` next to `Deformers.exe`.

NVIDIA's files are under NVIDIA's licence, not the GPL. Keep its text with them when you pass them on.
