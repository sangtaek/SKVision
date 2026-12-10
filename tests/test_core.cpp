#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <random>

#include "skv/blob.hpp"
#include "skv/measure.hpp"
#include "skv/shape_match.hpp"
#include "synthetic.hpp"

using namespace skv;
using namespace skvtest;

namespace {
const RotatedRect kTrainRoi{{320, 240}, 200, 160, 0};
ShapeModel trainedModel(Polarity pol = Polarity::Use) {
  ImageU8 tpl = makeScene(640, 480, {{320, 240, 0, 1}}, 1.0, 1);
  ShapeModelParams mp;
  mp.polarity = pol;
  return trainShapeModel(tpl, kTrainRoi, mp);
}
}  // namespace

// The plan's accuracy target: position repeatability of 1/20 pixel or better.
TEST(ShapeMatch, SubpixelAccuracyOnSyntheticPoses) {
  auto model = trainedModel();
  ASSERT_TRUE(model.valid());
  std::mt19937 rng(7);
  std::uniform_real_distribution<double> ux(200, 440), uy(170, 310), ua(-kPi, kPi);
  double maxPos = 0, sumPos = 0, maxAng = 0;
  const int N = 20;
  double totalMs = 0;
  for (int i = 0; i < N; ++i) {
    Pose2D truth{ux(rng), uy(rng), ua(rng), 1};
    ImageU8 img = makeScene(640, 480, {truth}, 2.0, 100 + i);
    auto t0 = std::chrono::steady_clock::now();
    auto m = findShapeModel(img, model, {});
    totalMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ASSERT_EQ(m.size(), 1u) << "pose " << i;
    double dp = std::hypot(m[0].pose.x - truth.x, m[0].pose.y - truth.y);
    double da = std::abs(wrapAngle(m[0].pose.angle - truth.angle));
    maxPos = std::max(maxPos, dp);
    sumPos += dp;
    maxAng = std::max(maxAng, da);
    EXPECT_GT(m[0].score, 0.85);
  }
  std::printf("[ShapeMatch] mean pos error %.4f px, max %.4f px, max angle error %.4f deg, avg time %.1f ms\n", sumPos / N,
              maxPos, rad2deg(maxAng), totalMs / N);
  EXPECT_LT(sumPos / N, 0.05);
  EXPECT_LT(maxPos, 0.1);
  EXPECT_LT(rad2deg(maxAng), 0.05);
}

TEST(ShapeMatch, MultipleInstancesAndOcclusion) {
  auto model = trainedModel();
  std::vector<Pose2D> truth = {{180, 160, 0.3, 1}, {560, 380, -2.0, 1}, {600, 150, 1.2, 1}};
  ImageF img(800, 560, 60.f);
  for (auto& p : truth) renderPart(img, p);
  fillRotatedRect(img, {{575, 385}, 40, 200, 0.4}, 120.f);  // occluder hides ~25% of part 2
  img = gaussianBlur(img, 0.6);
  addNoise(img, 2.0, 9);
  ShapeSearchParams sp;
  sp.maxMatches = 0;
  sp.minScore = 0.5;
  auto m = findShapeModel(toU8(img), model, sp);
  ASSERT_EQ(m.size(), 3u);
  for (auto& t : truth) {
    bool found = false;
    for (auto& r : m)
      if (std::hypot(r.pose.x - t.x, r.pose.y - t.y) < 0.3 && std::abs(wrapAngle(r.pose.angle - t.angle)) < deg2rad(0.3)) found = true;
    EXPECT_TRUE(found) << "missing instance at " << t.x << "," << t.y;
  }
}

TEST(ShapeMatch, ScaleSearch) {
  ImageU8 tpl = makeScene(640, 480, {{320, 240, 0, 1}}, 1.0, 1);
  ShapeModelParams mp;
  mp.scaleMin = 0.9;
  mp.scaleMax = 1.1;
  auto model = trainShapeModel(tpl, kTrainRoi, mp);
  Pose2D truth{300, 250, 0.7, 1.06};
  auto m = findShapeModel(makeScene(640, 480, {truth}, 2.0, 3), model, {});
  ASSERT_EQ(m.size(), 1u);
  EXPECT_NEAR(m[0].pose.x, truth.x, 0.15);
  EXPECT_NEAR(m[0].pose.y, truth.y, 0.15);
  EXPECT_NEAR(m[0].pose.scale, truth.scale, 0.003);
}

TEST(ShapeMatch, IgnorePolarityFindsInvertedPart) {
  auto model = trainedModel(Polarity::Ignore);
  ImageF img(640, 480, 190.f);
  renderPart(img, {330, 230, 0.5, 1}, 60.f, 190.f);
  auto m = findShapeModel(toU8(gaussianBlur(img, 0.6)), model, {});
  ASSERT_EQ(m.size(), 1u);
  EXPECT_NEAR(m[0].pose.x, 330, 0.2);
  auto strict = findShapeModel(toU8(gaussianBlur(img, 0.6)), trainedModel(Polarity::Use), {});
  EXPECT_TRUE(strict.empty());
}

TEST(ShapeMatch, SerializeRoundTrip) {
  auto model = trainedModel();
  auto copy = deserializeShapeModel(serializeShapeModel(model));
  Pose2D truth{350, 220, 0.2, 1};
  auto a = findShapeModel(makeScene(640, 480, {truth}, 2.0, 5), copy, {});
  ASSERT_EQ(a.size(), 1u);
  EXPECT_NEAR(a[0].pose.x, truth.x, 0.1);
}

TEST(ShapeMatch, NoFalsePositiveOnEmptyImage) {
  auto model = trainedModel();
  ImageF img(640, 480, 60.f);
  addNoise(img, 5.0, 11);
  fillCircle(img, {{300, 200}, 50}, 200.f);
  EXPECT_TRUE(findShapeModel(toU8(img), model, {}).empty());
}

// Edge position within 1/20 pixel on synthetic edges.
TEST(Caliper, SubpixelEdgeAccuracy) {
  double maxErr = 0;
  for (int i = 0; i < 20; ++i) {
    double edgeX = 100.0 + i * 0.137;
    double ang = deg2rad(-20 + 2.0 * i);
    ImageF img(220, 200, 40.f);
    // Half-plane edge through (edgeX, 100) with normal at `ang`.
    Point2d n{std::cos(ang), std::sin(ang)}, t{-n.y, n.x}, c{edgeX, 100};
    fillPolygon(img, {c + t * 300, c + t * 300 + n * 400, c - t * 300 + n * 400, c - t * 300}, 200.f);
    img = gaussianBlur(img, 0.8);
    addNoise(img, 2.0, 50 + i);
    CaliperParams p;
    p.region = {{edgeX - 3.3, 100 + 0.7}, 40, 12, ang};
    p.polarity = EdgePolarity::DarkToLight;
    auto r = runCaliper(toU8(img), p);
    ASSERT_EQ(r.edges.size(), 1u);
    // True distance from region centre to the edge line along the search direction.
    double expected = (c - p.region.center).dot(n);
    maxErr = std::max(maxErr, std::abs(r.edges[0].position - expected));
  }
  std::printf("[Caliper] max edge position error %.4f px\n", maxErr);
  EXPECT_LT(maxErr, 0.05);
}

TEST(Caliper, EdgePairWidth) {
  ImageF img(300, 100, 50.f);
  fillPolygon(img, {{100.3, 0}, {161.8, 0}, {161.8, 100}, {100.3, 100}}, 210.f);
  img = gaussianBlur(img, 0.8);
  CaliperParams p;
  p.region = {{130, 50}, 120, 20, 0};
  p.pairs = true;
  p.polarity = EdgePolarity::DarkToLight;
  p.expectedWidth = 60;
  auto r = runCaliper(toU8(img), p);
  ASSERT_EQ(r.pairs.size(), 1u);
  EXPECT_NEAR(r.pairs[0].width, 61.5, 0.05);
}

TEST(Fitting, LineCircleEllipse) {
  std::mt19937 rng(3);
  std::normal_distribution<double> n(0, 0.05);
  std::vector<Point2d> lp, cp, ep;
  for (int i = 0; i < 50; ++i) lp.push_back({10 + i * 2.0 + n(rng), 5 + i * 1.0 + n(rng)});
  lp.push_back({60, 100});  // outlier
  auto lf = fitLine(lp, 0.5);
  ASSERT_TRUE(lf);
  EXPECT_NEAR(std::tan(lf->line.angle()), 0.5, 1e-3);
  EXPECT_EQ(lf->inliers.size(), 50u);

  for (int i = 0; i < 40; ++i) {
    double a = 2 * kPi * i / 40;
    cp.push_back({120.3 + 45.2 * std::cos(a) + n(rng), 80.7 + 45.2 * std::sin(a) + n(rng)});
    ep.push_back({200 + 60 * std::cos(a) * std::cos(0.4) - 25 * std::sin(a) * std::sin(0.4),
                  150 + 60 * std::cos(a) * std::sin(0.4) + 25 * std::sin(a) * std::cos(0.4)});
  }
  auto cf = fitCircle(cp);
  ASSERT_TRUE(cf);
  EXPECT_NEAR(cf->circle.center.x, 120.3, 0.03);
  EXPECT_NEAR(cf->circle.radius, 45.2, 0.03);
  auto ef = fitEllipse(ep);
  ASSERT_TRUE(ef);
  EXPECT_NEAR(ef->ellipse.center.x, 200, 1e-6);
  EXPECT_NEAR(ef->ellipse.ra, 60, 1e-6);
  EXPECT_NEAR(ef->ellipse.rb, 25, 1e-6);
  EXPECT_NEAR(ef->ellipse.angle, 0.4, 1e-6);
}

TEST(Measure, FindCircleOnHole) {
  ImageF img(300, 300, 200.f);
  fillCircle(img, {{150.4, 149.7}, 60.25}, 40.f);
  img = gaussianBlur(img, 0.8);
  addNoise(img, 2.0, 4);
  FindCircleParams p;
  p.expected = {{148, 152}, 55};
  p.numCalipers = 24;
  p.caliper.polarity = EdgePolarity::DarkToLight;
  auto r = findCircle(toU8(img), p);
  ASSERT_TRUE(r.fit);
  EXPECT_NEAR(r.fit->circle.center.x, 150.4, 0.03);
  EXPECT_NEAR(r.fit->circle.center.y, 149.7, 0.03);
  EXPECT_NEAR(r.fit->circle.radius, 60.25, 0.05);
}

TEST(Measure, FindLineAndDistances) {
  ImageF img(300, 200, 30.f);
  fillPolygon(img, {{0, 80.25}, {300, 80.25}, {300, 200}, {0, 200}}, 220.f);
  img = gaussianBlur(img, 0.8);
  FindLineParams p;
  p.segment = {{40, 85}, {260, 85}};
  auto r = findLine(toU8(img), p);
  ASSERT_TRUE(r.fit);
  EXPECT_NEAR(r.fit->line.mid().y, 80.25, 0.03);
  EXPECT_NEAR(angleLineLine(r.fit->line, {{0, 0}, {1, 0}}), 0.0, 1e-3);
  EXPECT_NEAR(distancePointLine({100, 100}, r.fit->line), 19.75, 0.03);
  auto ip = intersectLines({{0, 0}, {10, 10}}, {{0, 10}, {10, 0}});
  ASSERT_TRUE(ip);
  EXPECT_NEAR(ip->x, 5, 1e-9);
}

TEST(Blob, CountsAndFeatures) {
  ImageF img(400, 300, 20.f);
  fillCircle(img, {{100, 100}, 30}, 220.f);
  fillRotatedRect(img, {{250, 150}, 120, 30, 0.5}, 220.f);
  fillCircle(img, {{350, 250}, 3}, 220.f);  // too small
  BlobParams p;
  p.minArea = 100;
  auto r = findBlobs(toU8(img), p);
  ASSERT_EQ(r.blobs.size(), 2u);
  EXPECT_NEAR(r.blobs[0].area, 120 * 30, 120);
  EXPECT_NEAR(r.blobs[0].angle, 0.5, 0.02);
  EXPECT_NEAR(r.blobs[1].centroid.x, 100, 0.05);
  EXPECT_GT(r.blobs[1].circularity, 0.8);
}
