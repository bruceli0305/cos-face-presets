#pragma once

#include "Client.h"
#include "../ChatTranslator/ScreenshotFrame.h"

namespace face {
inline constexpr std::size_t maxPhotoBytes = 1024 * 1024;
using Photo = std::vector<std::uint8_t>;
using PhotoSet = std::array<Photo, 3>;

std::optional<PhotoSet> MakePreviewPhotos(const chat::ScreenshotPixels& pixels, const PhotoArea& area);
}
