# Build tutorial

## Requirements

- Windows 10 or 11, x64
- Visual Studio 2022 with **Desktop development with C++** and the Windows 10/11 SDK
- MSVC v143 toolset

No .NET workload is needed the solution contains one C++ project.

## Build in Visual Studio

1. Open `SkidBase.sln`
2. Select `Release` and `x64`
3. `Build` → `Build Solution` (Ctrl+Shift+B)

## Build from the command line

```
msbuild SkidBase\SkidBase.vcxproj /m /p:Configuration=Release /p:Platform=x64
```

## Output

```
SkidBase\bin\skid.dll
```

A 64-bit DLL (`ConfigurationType` is `DynamicLibrary`, target name `skid`). Objects land in `SkidBase\build\obj\x64\Release`.

`SkidBase.sln` holds only this project, with `Debug|x64` and `Release|x64`. There is no UI, injector or .NET project to build.

## Loading it

Load `skid.dll` into the client with any injector. Once the game has finished loading, the module listens on `127.0.0.1:6969` and executes scripts sent to that socket, so nothing else may bind that port. Crash logs are written to `%LOCALAPPDATA%\SkidBaseV2\Crashlogs`.

## CI

`.github/workflows/build.yml` builds the project on `windows-latest` for pushes and pull requests to `main`, then uploads `SkidBase/bin/skid.dll` as the `skid-dll` artifact.

## thanks claude
