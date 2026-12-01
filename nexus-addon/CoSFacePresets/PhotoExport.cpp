#include "PhotoExport.h"

#include <cmath>
#include <wincodec.h>

namespace face {
namespace {
using Microsoft::WRL::ComPtr;

struct ComApartment {
    HRESULT status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~ComApartment() { if (SUCCEEDED(status)) CoUninitialize(); }
};

Photo EncodePhoto(IWICImagingFactory& factory, IWICBitmap& bitmap, const WICRect& crop, int maxEdge)
{
    ComPtr<IWICBitmapClipper> clipper;
    if (FAILED(factory.CreateBitmapClipper(clipper.GetAddressOf()))
        || FAILED(clipper->Initialize(&bitmap, &crop))) return {};
    const auto edge = std::max(crop.Width, crop.Height);
    const auto width = static_cast<UINT>(std::max(1, crop.Width * std::min(edge, maxEdge) / edge));
    const auto height = static_cast<UINT>(std::max(1, crop.Height * std::min(edge, maxEdge) / edge));
    IWICBitmapSource* source = clipper.Get();
    ComPtr<IWICBitmapScaler> scaler;
    if (edge > maxEdge) {
        if (FAILED(factory.CreateBitmapScaler(scaler.GetAddressOf()))
            || FAILED(scaler->Initialize(source, width, height, WICBitmapInterpolationModeFant))) return {};
        source = scaler.Get();
    }

    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    auto format = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, stream.GetAddressOf()))
        || FAILED(factory.CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf()))
        || FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))
        || FAILED(encoder->CreateNewFrame(frame.GetAddressOf(), nullptr))
        || FAILED(frame->Initialize(nullptr)) || FAILED(frame->SetSize(width, height))
        || FAILED(frame->SetPixelFormat(&format)) || FAILED(frame->WriteSource(source, nullptr))
        || FAILED(frame->Commit()) || FAILED(encoder->Commit())) return {};

    STATSTG info{};
    if (FAILED(stream->Stat(&info, STATFLAG_NONAME)) || !info.cbSize.QuadPart
        || FAILED(stream->Seek({}, STREAM_SEEK_SET, nullptr))) return {};
    if (info.cbSize.QuadPart > maxPhotoBytes) return {};
    const auto length = static_cast<ULONG>(info.cbSize.QuadPart);
    Photo photo(length);
    ULONG read = 0;
    if (FAILED(stream->Read(photo.data(), length, &read)) || read != length) return {};
    return photo;
}
}

std::optional<PhotoSet> MakePreviewPhotos(const chat::ScreenshotPixels& pixels, const PhotoArea& area)
{
    if (pixels.width <= 0 || pixels.height <= 0 || pixels.width > 16384 || pixels.height > 16384
        || pixels.bgra.size() != static_cast<std::size_t>(pixels.width) * pixels.height * 4
        || pixels.bgra.size() > 64u * 1024u * 1024u) return {};
    for (const auto value : {area.left, area.top, area.right, area.bottom})
        if (!std::isfinite(value) || value < 0 || value > 1) return {};

    const auto frameWidth = static_cast<float>(pixels.width);
    const auto frameHeight = static_cast<float>(pixels.height);
    const auto left = static_cast<int>(std::ceil(area.left * frameWidth));
    const auto top = static_cast<int>(std::ceil(area.top * frameHeight));
    const auto width = static_cast<int>(std::floor(area.right * frameWidth)) - left;
    const auto height = static_cast<int>(std::floor(area.bottom * frameHeight)) - top;
    if (width < 48 || height < 48) return {};

    // Keep all three crops inside the preview surface. The tighter crops favor
    // the upper area while keeping the center visible in a zoomed-in preview.
    const std::array crops{
        WICRect{left, top, width, height},
        WICRect{left + width / 8, top + height / 20, width * 3 / 4, height * 3 / 5},
        WICRect{left + width / 4, top + height / 10, width / 2, height * 2 / 5},
    };

    const ComApartment apartment;
    if (FAILED(apartment.status) && apartment.status != RPC_E_CHANGED_MODE) return {};
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(factory.GetAddressOf())))
        || FAILED(factory->CreateBitmapFromMemory(static_cast<UINT>(pixels.width), static_cast<UINT>(pixels.height),
            GUID_WICPixelFormat32bppBGRA, static_cast<UINT>(pixels.width) * 4,
            static_cast<UINT>(pixels.bgra.size()), const_cast<BYTE*>(pixels.bgra.data()), bitmap.GetAddressOf())))
        return {};

    PhotoSet photos;
    for (std::size_t i = 0; i < photos.size(); ++i) {
        for (const auto maxEdge : {1600, 1200, 900, 640, 480}) {
            photos[i] = EncodePhoto(*factory.Get(), *bitmap.Get(), crops[i], maxEdge);
            if (!photos[i].empty()) break;
        }
        if (photos[i].empty()) return {};
    }
    return photos;
}
}
