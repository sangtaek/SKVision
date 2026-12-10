# PLC interface

Every protocol uses the same signals and the same handshake.

## Handshake

1. The vision system shows **Ready** (online, idle).
2. The PLC writes **JobNumber** and **PartId** if needed, then sets **Trigger** (rising edge).
3. The vision system raises **Busy**, clears **Done**, acquires an image and runs the job.
4. It writes **Results**, **Pass**/**Fail**, **Error**/**ErrorCode** and **ResultCount**, increments **TriggerCount**, drops **Busy** and raises **Done**.
5. The PLC reads the results and sets **ResultAck** (rising edge), which clears **Done**. A new trigger also clears it. The PLC must drop **Trigger** before the next rising edge.

In hardware-trigger mode the camera's trigger line starts each inspection; the PLC sees the same Busy, Done and result signals and can skip the Trigger bit.

Writing a different **JobNumber** loads `jobs/<n>_*.json`. If no such file exists, **Error** is set with code 4.

| ErrorCode | Meaning |
|---|---|
| 0 | none |
| 1 | job error (an expression or tool failed to run) |
| 2 | camera timeout |
| 3 | camera error or no camera |
| 4 | job number not found |

**ClearError** (rising edge) clears Error. Turning the station **offline** (designer) clears Ready and ignores triggers.

## Modbus TCP (server, unit id ignored, default port 502)

Holding registers; function 4 reads the same map as input registers.

| Address | Direction | Content |
|---|---|---|
| 0 | PLC → vision | Control word: bit 0 Trigger, bit 1 ResultAck, bit 2 ClearError |
| 1 | PLC → vision | Job number |
| 2–9 | PLC → vision | Part id, 16 ASCII characters, 2 per register, high byte first |
| 100 | vision → PLC | Status word: bit 0 Ready, 1 Busy, 2 Done, 3 Pass, 4 Fail, 5 Error, 6 Online |
| 101 | vision → PLC | Error code |
| 102 | vision → PLC | Active job number |
| 103–104 | vision → PLC | Trigger count (uint32, high word first) |
| 105 | vision → PLC | Result count |
| 110–173 | vision → PLC | Results 0–31 as IEEE-754 float32, high word first |

Coils 0–2 mirror the control bits (functions 1, 5, 15). Discrete inputs 0–6 mirror the status bits (function 2). Functions 3, 4, 6 and 16 work on registers. Writes outside registers 0–9 return exception 2 (illegal address).

Results are the job's `outputs` in order. Booleans are sent as 1 or 0, and non-numeric outputs as 0.

## OPC UA (server, default port 4840, namespace `urn:skvision`)

String node ids, under `Objects/SKVision`:

| Node id | Type | Access |
|---|---|---|
| `Control.Trigger`, `Control.ResultAck`, `Control.ClearError` | Boolean | read/write |
| `Control.JobNumber` | Int32 | read/write |
| `Control.PartId` | String | read/write |
| `Status.Online`, `Status.Ready`, `Status.Busy`, `Status.Done`, `Status.Pass`, `Status.Fail`, `Status.Error` | Boolean | read |
| `Status.ErrorCode`, `Status.ActiveJob`, `Status.ResultCount` | Int32 | read |
| `Status.TriggerCount` | UInt32 | read |
| `Status.PartId` | String | read |
| `Results.Values` | Double[32] | read |
| `Results.Names` | String[32] | read |

Phase 1 runs OPC UA without encryption or user authentication (security policy None). Use it on a separate machine network until security is added.
