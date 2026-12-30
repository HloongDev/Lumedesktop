#include "platform/windows/stage_manager/stage_card_renderer.h"

#include <cmath>
#include <cstdlib>
#include <iostream>

namespace {

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

bool Near(float a, float b, float eps = 0.05f) {
    return std::fabs(a - b) <= eps;
}

void TestPerspectiveProjectionSymmetry() {
    using namespace lume::platform::windows::stage_manager;

    PerspectiveCardDraw leftCard;
    leftCard.centerX = 120.0f;
    leftCard.centerY = 300.0f;
    leftCard.width = 160.0f;
    leftCard.height = 100.0f;
    leftCard.tiltYDeg = 27.0f;
    leftCard.tiltXDeg = 0.0f;
    leftCard.scale = 1.0f;

    const auto leftQuad = ProjectCardQuad(leftCard, 400.0f, 900.0f, 1.0f);
    const float leftOuterHeight = leftQuad.y[3] - leftQuad.y[0];
    const float leftInnerHeight = leftQuad.y[2] - leftQuad.y[1];
    Check(leftOuterHeight > leftInnerHeight + 4.0f,
          "left-docked perspective card has taller outer (left) edge than inner (right) edge");
    Check(leftQuad.x[0] < leftQuad.x[1] && leftQuad.x[3] < leftQuad.x[2],
          "left-docked quad keeps valid left-to-right winding");

    // Mirror on right side with negative tiltYDeg: outer right edge should match left outer edge height.
    PerspectiveCardDraw rightCard = leftCard;
    rightCard.centerX = 400.0f - leftCard.centerX;
    rightCard.tiltYDeg = -leftCard.tiltYDeg;

    const auto rightQuad = ProjectCardQuad(rightCard, 400.0f, 900.0f, 1.0f);
    const float rightInnerHeight = rightQuad.y[3] - rightQuad.y[0];
    const float rightOuterHeight = rightQuad.y[2] - rightQuad.y[1];
    Check(rightOuterHeight > rightInnerHeight + 4.0f,
          "right-docked perspective card has taller outer (right) edge than inner (left) edge");
    Check(Near(leftOuterHeight, rightOuterHeight),
          "left and right docked cards have symmetric outer edge perspective height");
    Check(Near(leftInnerHeight, rightInnerHeight),
          "left and right docked cards have symmetric inner edge perspective height");

    // Flat card (0 deg tilt) projects to an exact axis-aligned rectangle of width x height.
    PerspectiveCardDraw flatCard = leftCard;
    flatCard.tiltYDeg = 0.0f;
    const auto flatQuad = ProjectCardQuad(flatCard, 400.0f, 900.0f, 1.0f);
    Check(Near(flatQuad.x[1] - flatQuad.x[0], flatCard.width), "flat card width matches");
    Check(Near(flatQuad.y[3] - flatQuad.y[0], flatCard.height), "flat card height matches");
}

void TestProjectedQuadHitTesting() {
    using namespace lume::platform::windows::stage_manager;

    PerspectiveCardDraw card;
    card.centerX = 140.0f;
    card.centerY = 320.0f;
    card.width = 180.0f;
    card.height = 112.0f;
    card.tiltYDeg = 27.0f;
    card.scale = 1.0f;

    const auto quad = ProjectCardQuad(card, 400.0f, 900.0f, 1.0f);

    // Center point must hit.
    Check(PointInProjectedQuad(card.centerX, card.centerY, quad), "center point hits projected quad");

    // Points just inside the outer and inner edges must hit.
    const float nearLeftX = quad.x[0] + 4.0f;
    const float nearRightX = quad.x[1] - 4.0f;
    Check(PointInProjectedQuad(nearLeftX, card.centerY, quad), "point inside outer edge hits");
    Check(PointInProjectedQuad(nearRightX, card.centerY, quad), "point inside inner edge hits");

    // Points outside horizontal bounds must miss.
    Check(!PointInProjectedQuad(quad.x[0] - 3.0f, card.centerY, quad), "point left of quad misses");
    Check(!PointInProjectedQuad(quad.x[1] + 3.0f, card.centerY, quad), "point right of quad misses");

    // Corner outside the tapered inner top edge (inside axis-aligned bounding box, but outside trapezoid) must miss.
    const float taperedCornerX = quad.x[1] - 1.0f;
    const float taperedCornerY = quad.y[0] + 1.0f;
    Check(taperedCornerY < quad.y[1], "tapered top-right sits below top-left");
    Check(!PointInProjectedQuad(taperedCornerX, taperedCornerY, quad),
          "point outside tapered perspective edge misses even inside bounding box");
}

}  // namespace

int main() {
    TestPerspectiveProjectionSymmetry();
    TestProjectedQuadHitTesting();
    return 0;
}
