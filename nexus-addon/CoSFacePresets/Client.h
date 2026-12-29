#pragma once

#include <windows.h>

#include "Appearance.h"

namespace face {
// The process handle is borrowed. The reader requests no write access.
Memory ClientMemory(HANDLE process, Address image);
bool HasAppearanceImportBindings(const Memory& memory, Editor editor);
ImportState ImportPreview(const Memory& memory, const PreviewTarget& expectedTarget,
    const Capture& expected, const Appearance& appearance, bool keepCurrentSex,
    std::optional<PartialImportPlan>* fallback = nullptr);

struct FooterAnchor {
    PreviewTarget target{};
    Address buttonPanel = 0;
    std::uint32_t buttonHandle = 0;
};

struct FooterPosition {
    // Normalized to the game viewport, with the origin at its upper left.
    float left;
    float middle;
    float top;
    Editor editor;
    float right;

    std::array<float, 2> InspectionButton(float displayWidth, float displayHeight, float width, float height) const;
};

std::optional<FooterAnchor> FindFooter(const Memory& memory);
std::optional<FooterPosition> ReadFooter(const Memory& memory, const FooterAnchor& anchor);

struct PhotoArea {
    float left;
    float top;
    float right;
    float bottom;
};

std::optional<PhotoArea> ReadMakeoverPhotoArea(const Memory& memory, const PreviewTarget& target);
}
