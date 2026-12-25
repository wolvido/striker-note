#include "editor_images.h"
#include <d2d1_3.h>
#include <d3d11.h>
#include <shlwapi.h>
#include <algorithm>
#include <cmath>
#ifdef _MSC_VER
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.Graphics.Imaging.h>
#endif

namespace fs=std::filesystem;
using Microsoft::WRL::ComPtr;

void EditorImages::Image::pdf(const fs::path& file,UINT page) {
#ifdef _MSC_VER
    using namespace winrt::Windows;
    using namespace Graphics::Imaging;
    auto input=Storage::StorageFile::GetFileFromPathAsync(file.wstring()).get();
    auto doc=Data::Pdf::PdfDocument::LoadFromFileAsync(input).get();
    if (!page || page>doc.PageCount()) return;
    auto sheet=doc.GetPage(page-1);
    auto size=sheet.Size();
    if (!(size.Width>0 && size.Height>0)) return;
    auto factor=std::min(1360.f/size.Width,1760.f/size.Height);
    Data::Pdf::PdfPageRenderOptions options;
    options.DestinationWidth(std::max(1u,UINT(size.Width*factor)));
    options.DestinationHeight(std::max(1u,UINT(size.Height*factor)));
    Storage::Streams::InMemoryRandomAccessStream stream;
    sheet.RenderToStreamAsync(stream,options).get();
    stream.Seek(0);
    auto decoder=BitmapDecoder::CreateAsync(stream).get();
    auto data=decoder.GetPixelDataAsync(BitmapPixelFormat::Bgra8,BitmapAlphaMode::Premultiplied,
        BitmapTransform{},ExifOrientationMode::IgnoreExifOrientation,ColorManagementMode::DoNotColorManage).get().DetachPixelData();
    pixels.assign(data.begin(),data.end());
    width=decoder.PixelWidth();
    height=decoder.PixelHeight();
#else
    (void)file; (void)page;
#endif
}

// SVG is rasterized on the existing image worker, never in the paint loop.
void EditorImages::Image::svg(const fs::path& file) {
    ComPtr<IStream> stream;
    ComPtr<ID3D11Device> gpu;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<ID2D1Factory1> factory;
    ComPtr<ID2D1Device> device;
    ComPtr<ID2D1DeviceContext> base;
    ComPtr<ID2D1DeviceContext5> dc;
    ComPtr<ID2D1SvgDocument> doc;
    if (FAILED(SHCreateStreamOnFileEx(file.c_str(),STGM_READ|STGM_SHARE_DENY_WRITE,0,FALSE,nullptr,&stream)) ||
        FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr,0,D3D11_SDK_VERSION,&gpu,nullptr,nullptr)) ||
        FAILED(gpu.As(&dxgi)) || FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,factory.GetAddressOf())) ||
        FAILED(factory->CreateDevice(dxgi.Get(),&device)) ||
        FAILED(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&base)) ||
        FAILED(base.As(&dc)) || FAILED(dc->CreateSvgDocument(stream.Get(),{800,600},&doc))) return;
    ComPtr<ID2D1SvgElement> root;
    doc->GetRoot(&root);
    if (!root) return;
    D2D1_SVG_VIEWBOX view{};
    root->GetAttributeValue(L"viewBox",D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX,&view,sizeof(view));
    auto dimension=[&](const wchar_t* key,float fallback) {
        D2D1_SVG_LENGTH length{};
        if (SUCCEEDED(root->GetAttributeValue(key,D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH,&length,sizeof(length))) &&
            length.units==D2D1_SVG_LENGTH_UNITS_NUMBER && length.value>0) return length.value;
        return fallback;
    };
    float w=dimension(L"width",view.width>0?view.width:800);
    float h=dimension(L"height",view.height>0?view.height:600);
    if (!std::isfinite(w+h) || w<.01f || h<.01f) return;
    float scale=std::min({2.f,1600.f/w,1200.f/h});
    D2D1_SIZE_U size{std::max(1u,UINT(w*scale)),std::max(1u,UINT(h*scale))};
    doc->SetViewportSize({w,h});
    auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1Bitmap1> target,cpu;
    if (FAILED(dc->CreateBitmap(size,nullptr,0,&props,&target))) return;
    dc->SetTarget(target.Get());
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(0,0.f));
    dc->SetTransform(D2D1::Matrix3x2F::Scale(scale,scale));
    dc->DrawSvgDocument(doc.Get());
    if (FAILED(dc->EndDraw())) return;
    props.bitmapOptions=D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    D2D1_MAPPED_RECT data{};
    pixels.resize(size.width*size.height*4);
    if (FAILED(dc->CreateBitmap(size,nullptr,0,&props,&cpu)) ||
        FAILED(cpu->CopyFromBitmap(nullptr,target.Get(),nullptr)) || FAILED(cpu->Map(D2D1_MAP_OPTIONS_READ,&data))) return;
    width=size.width; height=size.height;
    for (UINT i=0;i<height;i++) memcpy(pixels.data()+i*width*4,data.bits+i*data.pitch,width*4);
    cpu->Unmap();
}
