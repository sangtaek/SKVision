# Third-party components

SKVision's own code is proprietary. It uses these components:

| Component | Used for | License | How it is included |
|---|---|---|---|
| [stb_image, stb_image_write](https://github.com/nothings/stb) | Image file reading and writing | Public domain / MIT | Bundled in `third_party/stb` |
| [nlohmann/json](https://github.com/nlohmann/json) 3.11 | JSON | MIT | Downloaded by CMake |
| [cpp-httplib](https://github.com/yhirose/cpp-httplib) 0.70 | HTTP server | MIT | Downloaded by CMake (header only) |
| [open62541](https://github.com/open62541/open62541) 1.4 | OPC UA server | MPL-2.0 | Downloaded by CMake, statically linked, unmodified |
| [GoogleTest](https://github.com/google/googletest) | Tests only | BSD-3-Clause | Downloaded by CMake |
| [Basler pylon SDK](https://www.baslerweb.com/en/software/pylon/) | Basler cameras (optional) | Basler license | Installed separately, not redistributed by this repo |

MPL-2.0 is file-level copyleft: if open62541's own files are changed, those changes must be published. Using it unmodified in a closed product is allowed, with its license notice shipped alongside.

The Modbus TCP server is SKVision's own code (no libmodbus), so there is no LGPL dependency.

No AvernaVision code, binaries or decompiled sources are used.
