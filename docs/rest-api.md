# REST API

All paths are under the runtime's HTTP port (default 8080). Bodies are JSON unless noted. When the runtime is started with `--token T`, send `Authorization: Bearer T` or add `?token=T`.

| Method | Path | Purpose |
|---|---|---|
| GET | `/api/info` | Product, version, camera types, OPC UA availability |
| GET | `/api/status` | Camera, counts, online flag, job name, PLC table |
| POST | `/api/online` | `{online: bool}` |
| GET | `/api/tools` | Tool descriptors |
| GET / PUT | `/api/job` | Current job (PUT validates; 400 with `problems` if invalid) |
| POST | `/api/job/validate` | Returns `{problems: []}` |
| GET | `/api/jobs` | Job files in the jobs folder |
| POST | `/api/job/load`, `/api/job/save` | `{file: "1_name.json"}` |
| POST | `/api/model/train` | `{name, roi: {cx, cy, length, width, angle}, params: {contrast, angleStart, angleExtent, scaleMin, scaleMax, polarity}}`, trains on the current image |
| POST | `/api/trigger` | Software trigger; the result arrives as an event |
| POST | `/api/run` | Re-run the job on the current image; returns the result |
| POST | `/api/image` | Body: PNG/JPEG/BMP bytes. Runs the job on it (add `?run=0` to only load it) |
| GET | `/api/image/last.png`, `/api/image/<runId>.png` | Current image, or one from the history (last 20) |
| GET | `/api/result/last`, `/api/history` | Last result, recent results |
| GET / PUT | `/api/camera` | Camera configuration (PUT merges and reopens) |
| GET | `/api/plc` | PLC signal table |
| POST | `/api/plc/control` | Write PLC control signals (commissioning without a PLC) |
| GET | `/api/events` | Server-Sent Events: `result`, `status`, `job`, `error` |
