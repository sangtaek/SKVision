# SKVision

SKVision is a standalone machine-vision system: a C++20 vision library, an inspection runtime with cameras and PLC protocols, and a browser-based designer. It runs on Windows, Linux and macOS and does not depend on AvernaVision or any other vision package.

This is **Phase 1** of the plan "New vision product: architecture and plan": the minimal system that can run a real inspection on its own.

| Area | Phase 1 status |
|---|---|
| Subpixel shape matching | Edge-based geometric matcher with rotation, scale, multiple instances, occlusion tolerance and least-squares subpixel pose. Measured on synthetic images: **0.003 px mean / 0.006 px max position error, 0.012° max angle error**, about 17 ms for 640×480 and 360°. |
| Caliper and measurement | Edge and edge-pair caliper (**< 0.03 px** edge error), FindLine, FindCircle, line/circle/ellipse fitting with RANSAC, distance, angle, intersection. |
| Fixtures | `FindShape` outputs a fixture; any region tool given `fixture: "=find.fixture"` follows the part. |
| Blob | Threshold (fixed or Otsu), connected components, area/centroid/orientation/circularity, filtering. |
| Inspection flow | Jobs with **if/else, for and while loops**, variables, expressions, per-tool pass conditions, overall result. |
| Cameras | Simulator, image folder, Basler pylon (USB3/GigE) with **software, hardware (Line1) and free-run trigger**. |
| PLC | **Modbus TCP server** and **OPC UA server** sharing one trigger / busy / done / result handshake. |
| Designer | Web UI: toolbox, job tree, properties, image viewer with overlays, draggable regions, model training, PLC and camera panels. |

## Layout

```
core/        skv_core: images, filters, shape matching, caliper, fitting, blob (no third-party deps)
runtime/     skv_runtime: values, expressions, tools, job engine, cameras, PLC servers, station, REST API
apps/        skvision executable (runtime service + designer host)
designer/    the web designer (plain HTML/CSS/JS, no build step)
tests/       accuracy tests for the core, and runtime tests (job engine, Modbus and OPC UA handshakes)
docs/        job format and PLC interface
```

## Build

Requirements: CMake 3.20+, a C++20 compiler (Visual Studio 2022, GCC 11+, or Apple Clang 15+), and internet access on the first configure (CMake downloads nlohmann/json, cpp-httplib, open62541 and GoogleTest).

**Windows** (Developer PowerShell for VS 2022):

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
.\build\apps\Release\skvision.exe
```

With the Basler camera: install the **pylon SDK** (pylon 7 or later, free from Basler), then configure with `-DSKV_WITH_PYLON=ON`. If CMake does not find pylon, add `-Dpylon_DIR=<path to the folder that contains pylonConfig.cmake>`.

**macOS / Linux:**

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/apps/skvision
```

Options: `-DSKV_WITH_OPCUA=OFF` builds without OPC UA, `-DSKV_BUILD_RUNTIME=OFF` builds only the vision library and its tests.

## Run

```bash
skvision                                   # simulator camera, demo job, designer at http://127.0.0.1:8080
skvision --camera pylon --trigger hardware # first Basler camera, exposure starts on Line1
skvision --camera folder --source D:\images
skvision --host 0.0.0.0 --token secret     # open the designer from another PC: http://<pc>:8080/?token=secret
```

On first start the runtime writes `jobs/1_bracket_demo.json`, a demo for the simulated camera: it finds an L-shaped bracket, fixtures the tools to it, measures a slot width, a hole diameter, squareness and the arm width at three places (a loop), checks for scratches with a blob tool, and fails with "part not found" when the bracket is missing (an if/else). The simulator makes about 25% defective parts.

Ports: designer and REST API 8080, Modbus TCP 502, OPC UA 4840. On Linux and macOS port 502 needs root, so use `--modbus-port 1502` or similar.

### Designer workflow

1. **Trigger** (F5) acquires an image and runs the job. **Run on image** (F6) re-runs on the current image after an edit; edits are applied automatically.
2. Add a **FindShape** step, press **Train model from image…** and drag a rectangle around the part.
3. Add measurement tools. They are pre-wired to the last FindShape fixture. Drag their regions on the image; the regions follow the part in later images.
4. Add **If / else** or a **For loop** from the Flow list; click `then`, `else` or `do` in the job tree to add tools inside it.
5. Set a **Pass condition** per tool, e.g. `abs(slot.width - 12) <= 0.5`, and choose the **Outputs** sent to the PLC.
6. **Save** as `<n>_<name>.json`; the PLC selects job *n* by writing the job number.

## Documentation

- [Job format and expressions](docs/job-format.md)
- [PLC interface: Modbus TCP register map and OPC UA nodes](docs/plc-interface.md)
- [REST API](docs/rest-api.md)
- [Third-party licenses](THIRD_PARTY.md)

## Not in Phase 1 yet

Calibration (pixel to mm, lens distortion, hand-eye), EtherNet/IP and PROFINET, sub-jobs and parallel branches, multiple cameras per station, GenTL producers other than pylon, color tools, OCR/codes and deep learning are later phases of the plan. The Basler pylon backend is written against the pylon C++ API but has not yet been built against the SDK or run on a camera; it needs a first test on the Windows PC.
