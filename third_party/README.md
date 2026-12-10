# Vendored files

These copies are build inputs. Record the upstream identity and digest here,
and update both when a file changes.

| File | Upstream | Version | SHA-256 |
|---|---|---|---|
| `nlohmann/json.hpp` | nlohmann/json | 3.11.3 | `9bea4c8066ef4a1c206b2be5a36302f8926f7fdc6087af5d20b417d0cf103ea6` |
| `openrgb/OpenRGBPluginInterface.h` | OpenRGB plugin API | 5 | `ec7adcdb1045e342982e4c741f25d2f4a5595a53f7f5e18a28e9d4ce890321d4` |
| `openrgb/RGBControllerInterface.h` | OpenRGB plugin API | 5 | `76d4589a0be91f5de064b5ab7034876af5d9a8b488f63a7e4ccc2abd1bc92651` |
| `openrgb/filesystem.h` | OpenRGB plugin API | 5 | `e5cd96775e73e117fdfc1bf84be02a21ca292e860e7cd6f2690f8ef0c1edb5c9` |

The OpenRGB headers must match the API version that OpenRGB loads. A host
build uses this plugin only when `GetPluginAPIVersion` and the plugin metadata
both report the same version.

`RGBControllerInterface.h` has one local change: `matrix_map_type::Set` casts
the matrix dimensions to `std::size_t` before multiplying them, so the size
cannot overflow a 32-bit `unsigned int` (CWE-190). The digest above covers the
patched file. Reapply the change, and update the digest, after an upstream
update.
