# Job format

A job is a JSON file. The designer edits it, and you can also write it by hand.

```json
{
  "name": "Bracket",
  "variables": { "nominalSlot": 12.0, "tolSlot": 0.5, "widths": [] },
  "steps": [
    { "id": "find", "tool": "FindShape", "params": { "model": "bracket", "minScore": 0.6 } },
    { "id": "present", "type": "if", "condition": "find.found",
      "then": [
        { "id": "slot", "tool": "Caliper",
          "params": { "fixture": "=find.fixture",
                      "region": { "cx": 552, "cy": 344, "length": 40, "width": 30, "angle": 90 },
                      "mode": "pair", "polarity": "lightToDark" },
          "pass": "abs(slot.width - nominalSlot) <= tolSlot" }
      ],
      "else": [ { "type": "fail", "message": "part not found" } ] }
  ],
  "pass": "",
  "outputs": [ { "name": "slotWidth", "expr": "slot.width" } ],
  "models": { "bracket": "SKVSHAPE 1 ..." }
}
```

## Steps

| type | fields | meaning |
|---|---|---|
| `tool` (default) | `id`, `tool`, `params`, optional `pass`, `enabled` | Runs a tool. Its outputs become the record `<id>`, e.g. `slot.width`. `<id>.pass` is the tool result. |
| `if` | `condition`, `then`, `else` | Runs one branch. |
| `for` | `var`, `from` (default 0), `to` (exclusive), optional `step`, `maxIterations`, `body` | Counted loop. `var` holds the index. |
| `while` | `condition`, `maxIterations` (default 1000), `body` | Loop while the condition holds. |
| `set` | `var`, `expr` | Assigns a variable. |
| `fail` | optional `condition`, `message` | Marks the run as failed (the run continues). |

A tool **passes** when its `pass` expression is true. Without one, it passes when its `found` output is true. The **job passes** when every executed tool passed and no `fail` step fired, unless the job sets its own `pass` expression. A runtime error in an expression stops the run and reports an error (PLC error code 1).

## Parameters and expressions

A parameter value is literal JSON. A string that starts with `=` is an expression, anywhere inside objects too: `"cx": "=447 + 30 * i"`.

The variables are the job `variables`, the records of tools that already ran, loop variables, `image` (the acquired image), `partId` and `frameId`.

| Syntax | Examples |
|---|---|
| Arithmetic | `+ - * / %`, unary `-` |
| Comparison | `== != < <= > >=` |
| Logic | `&& \|\| !`, also `and or not` |
| Members | `find.x`, `find.pose.angle`, `line.x1`, `circle.diameter`, `list.length` |
| Index | `blob.blobs[0].area`, `armWidths[i]` |
| Literals | `1.5`, `"text"`, `true`, `false`, `null`, `[1, 2, 3]` |
| Functions | `abs min max sqrt pow round floor ceil int str len sum mean`, `sin cos tan atan2` (degrees), `dist(p, q)`, `point(x, y)`, `append(list, v)`, `if(cond, a, b)` (lazy) |

Angles are degrees everywhere a user sees them: tool parameters, outputs, expressions and the PLC.

## Coordinates and fixtures

Pixel centres are at integer coordinates; (0, 0) is the centre of the top-left pixel. Regions are written in the coordinates of the image they were taught on. `FindShape` outputs `fixture`, the transform from teach-image coordinates onto the part found now. A tool with `"fixture": "=find.fixture"` maps its region through that transform, so the region follows the part. The `Fixture` tool builds the same transform from any pose and a reference pose.

## Tools

| Tool | Main outputs |
|---|---|
| FindShape | `found count score x y angle scale pose fixture poses scores fixtures` |
| Fixture | `fixture` |
| Caliper (edge / pair) | `found count edge position edges width center widths` |
| FindLine | `found line angle rms edgeCount` |
| FindCircle | `found circle x y radius diameter rms edgeCount` |
| Distance / Angle / Intersect | `distance` / `angle` / `point x y` |
| Blob | `found count blobs area totalArea threshold` (each blob: `area x y width height angle circularity elongation center`) |
| Gaussian, LoadImage | `image` |
| Calc | `value` |

`GET /api/tools` returns every tool's parameters with types, defaults and descriptions.

## Shape models

`models` maps a name to a trained shape model in SKVision's text format. Train one in the designer, or with `POST /api/model/train`, on the current image.
