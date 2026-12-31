#pragma once

#include <windows.h>
#include <d2d1.h>
#include <wrl/client.h>
#include <filesystem>
#include <string>
#include <thread>
#include <memory>
class FlowDrawing;
#include <vector>
#include "blocks.h"

// Only the displayed pane decodes images. One bounded worker at a time,
// and only for references encountered during painting.
class EditorImages {
public:
    enum class Kind { file, lightDiagram, darkDiagram };
    static Kind diagramKind(bool dark) { return dark ? Kind::darkDiagram : Kind::lightDiagram; }
    bool failedDiagram(const std::wstring& source, bool dark) const;
    static constexpr UINT ready = WM_APP + 77;
    void reset();
    bool empty() const { return images_.empty(); }
    void beginFrame() { for (auto& image : images_) image.visible = false; }
    void discardDevice();
    void draw(HWND window, ID2D1RenderTarget& target, const std::filesystem::path& root,
              const std::filesystem::path& folder, const std::wstring& name,
              ImageSize size, D2D1_RECT_F area, IDWriteTextFormat* font, ID2D1Brush* brush, Kind kind = Kind::file);
    bool finish(); // A failed diagram needs to be projected as editable code.
    ImageSize displayed(const std::wstring& name, ImageSize size, float width, Kind kind = Kind::file) const;
    float height(const std::wstring& name, ImageSize size, float width, Kind kind = Kind::file) const;
private:
    friend struct EditorLayoutTest;
    struct Image {
        std::wstring name;
        Kind kind = Kind::file;
        bool matches(const std::wstring& key, Kind type) const { return kind == type && name == key; }
        void raster(const std::filesystem::path& file);
        void diagram();
        std::shared_ptr<FlowDrawing> flow;
        UINT width{}, height{};
        bool visible = false;
        std::vector<BYTE> pixels;
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
        void svg(const std::filesystem::path& file);
        void pdf(const std::filesystem::path& file, UINT page);
        void decode(const std::filesystem::path& root, const std::filesystem::path& folder);
    };
    std::vector<Image> images_;
    unsigned generation_{}, pendingGeneration_{};
    Image pending_;
    std::jthread worker_;
};
