#include "editor_images.h"
#include "flow_drawing.h"
#include "vault_paths.h"
#include <wincodec.h>
#include <algorithm>
#include <cmath>

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

void EditorImages::Image::decode(const fs::path& root, const fs::path& folder) {
    if (folder.empty() || name.empty() || name.find(L':') != name.npos ||
        name.find(L'\0') != name.npos || fs::path(name).has_root_path()) return;
    auto local=name;
    UINT page=1;
    if (auto pos=name.rfind(L"#page=");pos!=name.npos && pos>=4 && !_wcsnicmp(name.c_str()+pos-4,L".pdf",4)) {
        auto n=name.substr(pos+6);
        if (n.empty() || n.size()>7 || n.find_first_not_of(L"0123456789")!=n.npos) return;
        page=std::stoul(n);
        local.resize(pos);
    }
    const auto boundary = root.empty() ? folder : root;
    std::error_code ec;
    fs::path file;
    for (const auto& base : {folder, boundary}) {
        const auto candidate = (base / local).lexically_normal();
        if (pathInVault(candidate, boundary).empty()) continue;
        const auto resolved = fs::canonical(candidate, ec);
        if (ec || pathInVault(resolved, boundary).empty() || !fs::is_regular_file(resolved, ec)) continue;
        file = resolved;
        break;
    }
    if (file.empty() || fs::file_size(file, ec) > 64 * 1024 * 1024 || ec) return;
    if (!_wcsicmp(file.extension().c_str(),L".pdf")) return pdf(file,page);
    if (!_wcsicmp(file.extension().c_str(),L".svg")) return svg(file);
    raster(file);
}

void EditorImages::Image::raster(const fs::path& file) {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ,
                WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame))) return;
    UINT w{}, h{};
    if (FAILED(frame->GetSize(&w,&h)) || !w || !h || static_cast<UINT64>(w)*h > 80000000) return;
    const auto factor = kind == Kind::file ? std::min({1., 1200. / w, 800. / h})
                                          : std::min({1., 2400. / w, 2400. / h});
    w = std::max(1u, static_cast<UINT>(w*factor));
    h = std::max(1u, static_cast<UINT>(h*factor));
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(frame.Get(), w, h, WICBitmapInterpolationModeFant)) ||
        FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA,
                WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return;
    pixels.resize(w*h*4);
    if (FAILED(converter->CopyPixels(nullptr, w*4, w*h*4, pixels.data()))) return;
    width = w;
    height = h;
}

void EditorImages::reset() {
    ++generation_;
    images_.clear();
}

void EditorImages::discardDevice() {
    for (auto& image : images_) image.bitmap.Reset();
}

bool EditorImages::finish() {
    if (!worker_.joinable()) return false;
    bool failed = false;
    worker_.join();
    if (pendingGeneration_ == generation_) {
        // Keep every visible entry, including missing images, to avoid
        // repeatedly decoding the same files in a tall viewport.
        while (images_.size() >= 12) {
            const auto victim = std::ranges::find(images_, false, &Image::visible);
            if (victim == images_.end()) break;
            images_.erase(victim);
        }
        failed = pending_.kind != Kind::file && !pending_.width;
        images_.push_back(std::move(pending_));
    }
    pending_ = {};
    return failed;
}

bool EditorImages::failedDiagram(const std::wstring& source, bool dark) const {
    return std::ranges::any_of(images_, [&](const Image& image) {
        return !image.width && image.matches(source, diagramKind(dark));
    });
}

ImageSize EditorImages::displayed(const std::wstring& name, ImageSize size, float width, Kind kind) const {
    const auto it=std::ranges::find_if(images_, [&](const Image& image) { return image.matches(name, kind); });
    if (it==images_.end() || !it->width) return {};
    if (kind != Kind::file) {
        const float w = std::min(width, float(it->width));
        return {w, w * it->height / it->width};
    }
    return size.fit(width,float(it->width),float(it->height));
}

float EditorImages::height(const std::wstring& name, ImageSize size, float width, Kind kind) const {
    const auto fit=displayed(name,size,width,kind);
    return fit.height ? 8+fit.height : 32;
}

void EditorImages::draw(HWND window, ID2D1RenderTarget& target, const fs::path& root,
        const fs::path& folder, const std::wstring& name, ImageSize size, D2D1_RECT_F area,
        IDWriteTextFormat* font, ID2D1Brush* brush, Kind kind) {
    auto it = std::ranges::find_if(images_, [&](const Image& image) { return image.matches(name, kind); });
    if (it == images_.end() && !worker_.joinable() && (kind != Kind::file || !folder.empty())) {
        pendingGeneration_ = generation_;
        pending_.name = name;
        pending_.kind = kind;
        worker_ = std::jthread([this, root, folder, window] {
            const auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (SUCCEEDED(hr)) {
                try {
                    if (pending_.kind == Kind::file) pending_.decode(root, folder);
                    else pending_.diagram();
                } catch (const std::exception&) {}
                CoUninitialize();
            }
            PostMessageW(window, ready, 0, 0);
        });
    }
    if (it != images_.end()) it->visible = true;
    if (it != images_.end() && it->width) {
        if (!it->flow && !it->bitmap)
            target.CreateBitmap(D2D1::SizeU(it->width,it->height), it->pixels.data(), it->width*4,
                D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                D2D1_ALPHA_MODE_PREMULTIPLIED)), it->bitmap.GetAddressOf());
        if (it->flow || it->bitmap) {
            area.top += 4;
            area.bottom -= 4;
            const auto fit = displayed(name, size, area.right-area.left, kind);
            if (kind != Kind::file) area.left += (area.right-area.left-fit.width) / 2;
            area.right = area.left + fit.width;
            if (it->flow) it->flow->draw(target, area);
            else target.DrawBitmap(it->bitmap.Get(), area);
            return;
        }
    }
    const std::wstring_view label = kind == Kind::file ? std::wstring_view(name) : L"Rendering diagram…";
    target.DrawText(label.data(), static_cast<UINT32>(label.size()), font, area, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
