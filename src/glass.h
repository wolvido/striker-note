#pragma once
#include <windows.h>
#include <d2d1.h>
#include <wrl/client.h>

namespace glass {
enum class Mode {solid,wallpaper,behind};
Mode mode();
bool unblurred();
int strength();
bool apply(HWND owner,Mode requested,int level);
void refreshWallpaper();
bool live();

// The bitmap belongs to its Direct2D target, not to a document or theme.
class Layer {
    Microsoft::WRL::ComPtr<ID2D1Bitmap> image;
    unsigned revision{};
public:
    void reset(){image.Reset();}
    void paint(HWND window,ID2D1RenderTarget& target,COLORREF tint,bool sidebar);
};
}
