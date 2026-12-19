# RealMask Source for OBS

[English](README.md) | [Chinese](README-zh.md)

Thin GPL-2.0-or-later OBS bridge for the separate RealMask core process.

The module registers one synchronized `OBS_SOURCE_TYPE_INPUT` video source. It
opens the core-owned Direct3D 11 shared texture on the OBS adapter reported by
`gs_get_device_obj()`, uses the versioned named-pipe protocol, and falls back to
a locally rendered brand standby texture when the pipe closes or no heartbeat
arrives within 400 ms.

The plugin contains no face model, identity asset, authorization ledger, or
commercial inference code.

## Build

The plugin build expects OBS 33.x development files and exposes the standard
`OBS::libobs` CMake target:

```powershell
cmake -S . -B build
cmake --build build --config Release
```

Protocol-only checks can be built without OBS:

```powershell
cmake -S . -B build-tests -DREALMASK_BUILD_PLUGIN=OFF
cmake --build build-tests --config Release
ctest --test-dir build-tests -C Release --output-on-failure
```

The pipe name is fixed to `\\.\pipe\realmask_obs_bridge_v1`. The plugin source
type id is `realmask_persona_output`.
