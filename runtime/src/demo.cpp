// Demo job for the simulated camera: locate a bracket, fixture the measurement
// tools to it, measure a slot, a hole, the arm width at three places (loop),
// check for scratches, and branch when the part is missing.
#include "skv/runtime/demo.hpp"

#include "skv/filters.hpp"
#include "skv/shape_match.hpp"

namespace skv::rt {

void renderDemoBracket(ImageF& img, const Pose2D& pose, float fg, float bg, int defect);  // camera.cpp

ImageU8 demoTeachImage() {
  ImageF img(1024, 768, 55.f);
  renderDemoBracket(img, {512, 384, 0, 1}, 185.f, 55.f, 0);
  return toU8(gaussianBlur(img, 0.7));
}

json makeDemoJob() {
  ShapeModelParams mp;
  mp.contrast = 20;
  ShapeModel m = trainShapeModel(demoTeachImage(), {{512, 384}, 200, 160, 0}, mp);
  // Teach-image coordinates: the bracket origin is at (512, 384), angle 0.
  json steps = json::array({
      {{"id", "find"}, {"tool", "FindShape"}, {"params", {{"model", "bracket"}, {"minScore", 0.6}}}},
      {{"id", "partPresent"},
       {"type", "if"},
       {"condition", "find.found"},
       {"then",
        json::array({
            {{"id", "slot"},
             {"tool", "Caliper"},
             {"params",
              {{"fixture", "=find.fixture"},
               {"region", {{"cx", 552}, {"cy", 344}, {"length", 40}, {"width", 30}, {"angle", 90}}},
               {"mode", "pair"},
               {"polarity", "lightToDark"},
               {"expectedWidth", "=nominalSlot"}}},
             {"pass", "slot.found && abs(slot.width - nominalSlot) <= tolSlot"}},
            {{"id", "hole"},
             {"tool", "FindCircle"},
             {"params",
              {{"fixture", "=find.fixture"},
               {"circle", {{"x", 457}, {"y", 414}, {"radius", 16}}},
               {"searchLength", 14},
               {"projectionLength", 4},
               {"polarity", "darkToLight"}}},
             {"pass", "hole.found && abs(hole.diameter - nominalHole) <= tolHole"}},
            {{"id", "topEdge"},
             {"tool", "FindLine"},
             {"params", {{"fixture", "=find.fixture"}, {"segment", {{"x1", 432}, {"y1", 314}, {"x2", 592}, {"y2", 314}}}}}},
            {{"id", "leftEdge"},
             {"tool", "FindLine"},
             {"params", {{"fixture", "=find.fixture"}, {"segment", {{"x1", 422}, {"y1", 324}, {"x2", 422}, {"y2", 444}}}}}},
            {{"id", "square"},
             {"tool", "Angle"},
             {"params", {{"a", "=topEdge.line"}, {"b", "=leftEdge.line"}}},
             {"pass", "abs(square.angle - 90) <= 0.5"}},
            {{"id", "arm"},
             {"type", "for"},
             {"var", "i"},
             {"from", "0"},
             {"to", "3"},
             {"body",
              json::array({
                  {{"id", "armw"},
                   {"tool", "Caliper"},
                   {"params",
                    {{"fixture", "=find.fixture"},
                     {"region", {{"cx", "=584 + 5 * i"}, {"cy", 344}, {"length", 90}, {"width", 6}, {"angle", 90}}},
                     {"mode", "pair"},
                     {"polarity", "darkToLight"},
                     {"expectedWidth", 60}}}},
                  {{"type", "set"}, {"var", "armWidths"}, {"expr", "append(armWidths, if(armw.found, armw.width, 0))"}},
              })}},
            {{"id", "scratch"},
             {"tool", "Blob"},
             {"params",
              {{"fixture", "=find.fixture"},
               {"region", {{"cx", 457}, {"cy", 344}, {"length", 56}, {"width", 44}, {"angle", 0}}},
               {"threshold", 120},
               {"objects", "dark"},
               {"minArea", 15}}},
             {"pass", "scratch.count == 0"}},
        })},
       {"else", json::array({{{"type", "fail"}, {"message", "part not found"}}})}},
  });
  return {
      {"name", "Bracket demo"},
      {"description", "Demo for the simulated camera. Locates the bracket and checks slot width, hole diameter, squareness, arm width and scratches."},
      {"variables", {{"nominalSlot", 12.0}, {"tolSlot", 0.5}, {"nominalHole", 32.0}, {"tolHole", 0.6}, {"armWidths", json::array()}}},
      {"steps", steps},
      {"pass", ""},
      {"outputs",
       json::array({
           {{"name", "x"}, {"expr", "if(find.found, find.x, 0)"}},
           {{"name", "y"}, {"expr", "if(find.found, find.y, 0)"}},
           {{"name", "angle"}, {"expr", "if(find.found, find.angle, 0)"}},
           {{"name", "slotWidth"}, {"expr", "slot.width"}},
           {{"name", "holeDiameter"}, {"expr", "hole.diameter"}},
           {{"name", "squareness"}, {"expr", "square.angle"}},
           {{"name", "armWidthMin"}, {"expr", "min(armWidths)"}},
           {{"name", "armWidthMax"}, {"expr", "max(armWidths)"}},
       })},
      {"models", {{"bracket", serializeShapeModel(m)}}},
  };
}

}  // namespace skv::rt
