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

## NVIDIA DLSS

NVIDIA's SDK is not free software and its licence doesn't go together with the GPL. So it isn't in this repository or in the downloads, and **you may not pass on a program built with it**. For yourself:

1. Get the [DLSS SDK](https://github.com/NVIDIA/DLSS) and put its headers in `include` and the static library `nvsdk_ngx_d.lib` in `lib` of one folder.
2. Add `-DDLSS_SDK_DIR=C:/path/to/that/folder` to the `cmake` command above.
3. Put `nvngx_dlss.dll` next to `Deformers.exe`.
