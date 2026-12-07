#ifdef INFINITE_DESKTOP_XREAL
#include "id_common.h"
#undef min
#undef max
#include <d2d1_1.h>
#include <condition_variable>
#include <mutex>
#include <deque>
#include <thread>
#include <memory>
#include <unordered_map>
#include "id_xreal_periphery.h"
#include "id_xreal_room.h"

namespace {
using Microsoft::WRL::ComPtr;
struct Shot { HWND hwnd{}; DWORD pid{}; int width{}, height{}; std::vector<uint32_t> pixels; };
struct Work {
    std::mutex lock;
    std::condition_variable changed;
    std::deque<HWND> wanted;
    std::vector<Shot> ready;
    bool stop = false;
};

bool Capture(Shot& s) {
    RECT r{};
    DWORD affinity = 0;
    if (!IsWindowVisible(s.hwnd) || IsIconic(s.hwnd) || IsHungAppWindow(s.hwnd) ||
        (GetWindowDisplayAffinity(s.hwnd,&affinity) && affinity) || !GetWindowRect(s.hwnd,&r)) return false;
    GetWindowThreadProcessId(s.hwnd,&s.pid);
    s.width = r.right-r.left; s.height = r.bottom-r.top;
    if (s.width<=0 || s.height<=0 || uint64_t(s.width)*s.height>12*1024*1024) return false;
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER),s.width,-s.height,1,32,BI_RGB};
    ScopedDC dc(CreateCompatibleDC(nullptr));
    void* bits = nullptr;
    ScopedBitmap bmp(CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&bits,nullptr,0));
    if (!dc || !bmp || !bits) return false;
    auto previous = SelectObject(dc,bmp);
    bool ok = PrintWindow(s.hwnd,dc,2 /* PW_RENDERFULLCONTENT */) != FALSE;
    GdiFlush();
    if (ok) {
        auto p = static_cast<uint32_t*>(bits);
        s.pixels.assign(p,p+size_t(s.width)*s.height);
    }
    SelectObject(dc,previous);
    return ok;
}

// PrintWindow is synchronous and a third-party window may stop responding.
// Only the worker touches its DIB; rendering and shutdown never wait on it.
class CornerImages {
    std::shared_ptr<Work> work = std::make_shared<Work>();
public:
    CornerImages() {
        std::thread([w=work] {
            std::unique_lock lock(w->lock);
            while (!w->stop) {
                w->changed.wait(lock,[&]{return w->stop || !w->wanted.empty();});
                if (w->stop) break;
                Shot s; s.hwnd = w->wanted.front(); w->wanted.pop_front();
                lock.unlock();
                bool ok = Capture(s);
                lock.lock();
                if (ok && !w->stop) {
                    if (w->ready.size()>=8) w->changed.wait(lock,[&]{return w->stop || w->ready.size()<8;});
                    if(!w->stop) w->ready.push_back(std::move(s));
                }
            }
        }).detach();
    }
    ~CornerImages() { std::lock_guard lock(work->lock); work->stop=true; work->changed.notify_one(); }
    void Request(std::vector<HWND> windows) {
        std::lock_guard lock(work->lock);
        auto& pending=work->wanted;
        std::erase_if(pending,[&](HWND h){return std::find(windows.begin(),windows.end(),h)==windows.end();});
        for(HWND h:windows) if(std::find(pending.begin(),pending.end(),h)==pending.end()) pending.push_back(h);
        work->changed.notify_one();
    }
    std::vector<Shot> Take() {
        std::vector<Shot> result;
        std::lock_guard lock(work->lock);
        result.swap(work->ready);
        work->changed.notify_one();
        return result;
    }
};
struct Image { DWORD pid{}; ComPtr<ID2D1Bitmap1> bitmap; };
std::unique_ptr<CornerImages> worker;
std::unordered_map<HWND,Image> images;
std::vector<HWND> order;
ULONGLONG nextRefresh = 0;
ComPtr<IWICBitmap> wallpaperSource;
ComPtr<ID2D1BitmapBrush> wallpaper;
ComPtr<ID2D1SolidColorBrush> base;

D2D1_RECT_F AsFloat(RECT r) { return {float(r.left),float(r.top),float(r.right),float(r.bottom)}; }
}

void ClearXrealPeriphery() {
    images.clear(); order.clear(); wallpaper.Reset(); wallpaperSource.Reset(); base.Reset();
    nextRefresh = 0;
    if (worker) worker->Request({});
}

void DrawXrealPeriphery(ID2D1DeviceContext* ctx, const RECT& monitor, const RECT& work, float degrees) {
    const bool room=XrealRoomActive();
    if (!g_app || (!room && std::abs(degrees)<0.001f)) return;
    AppState& app = *g_app;
    float width = float(monitor.right-monitor.left), height = float(monitor.bottom-monitor.top);
    const auto inverse = D2D1::Matrix3x2F::Rotation(-degrees, D2D1::Point2F(width/2,height/2));
    D2D1_RECT_F bounds = AsFloat(work);
    for (float x : {float(work.left),float(work.right)}) for (float y : {float(work.top),float(work.bottom)}) {
        auto pt = inverse.TransformPoint({x,y});
        bounds.left = std::min(bounds.left,pt.x); bounds.right = std::max(bounds.right,pt.x);
        bounds.top = std::min(bounds.top,pt.y); bounds.bottom = std::max(bounds.bottom,pt.y);
    }
    if (!room) {
        if (!base) {
            COLORREF c=GetSysColor(COLOR_BACKGROUND);
            ctx->CreateSolidColorBrush(D2D1::ColorF(GetRValue(c)/255.f,GetGValue(c)/255.f,GetBValue(c)/255.f),&base);
        }
        if (base) ctx->FillRectangle(bounds,base.Get());
        if (app.wallWic.Get()!=wallpaperSource.Get()) {
            wallpaper.Reset(); wallpaperSource = app.wallWic;
            ComPtr<ID2D1Bitmap1> bmp;
            if (wallpaperSource && SUCCEEDED(ctx->CreateBitmapFromWicBitmap(wallpaperSource.Get(),&bmp))) {
                auto bp = D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_MIRROR,D2D1_EXTEND_MODE_MIRROR);
                static_cast<ID2D1RenderTarget*>(ctx)->CreateBitmapBrush(bmp.Get(),bp,&wallpaper);
                if (wallpaper) {
                    auto s=bmp->GetSize();
                    wallpaper->SetTransform(D2D1::Matrix3x2F::Scale(width/s.width,height/s.height));
                }
            }
        }
        if (wallpaper) ctx->FillRectangle(bounds,wallpaper.Get());
    }
    if (!worker) worker=std::make_unique<CornerImages>();
    for (auto& s : worker->Take()) {
        DWORD pid=0; GetWindowThreadProcessId(s.hwnd,&pid);
        if (!pid || pid!=s.pid) continue;
        auto p = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE));
        ComPtr<ID2D1Bitmap1> bmp;
        if (SUCCEEDED(ctx->CreateBitmap(D2D1::SizeU(s.width,s.height),s.pixels.data(),s.width*4,&p,&bmp)))
            images[s.hwnd]={pid,std::move(bmp)};
    }
    auto now=GetTickCount64();
    bool refresh=now>=nextRefresh;
    if (refresh) {
        nextRefresh=now+(room?40:120);
        order.clear();
        EnumWindows([](HWND h,LPARAM p)->BOOL {
            if (IsTracked(*g_app,h)) reinterpret_cast<std::vector<HWND>*>(p)->push_back(h);
            return TRUE;
        },reinterpret_cast<LPARAM>(&order));
    }
    struct PanelDraw {
        HWND hwnd; ID2D1Bitmap1* bitmap; D2D1_RECT_F dst,src; D2D1_MATRIX_4X4_F projection; float depth;
    };
    std::vector<PanelDraw> panels;
    std::vector<HWND> wanted;
    for (auto it=order.rbegin();it!=order.rend();++it) {
        auto w=std::find_if(app.wins.begin(),app.wins.end(),[&](const auto& win){return win.hwnd==*it;});
        if (w==app.wins.end()) continue;
        auto coord=[&](LONG x,LONG y) -> D2D1_POINT_2F {
            if (app.overview) return {float(OvClientX(app,x)+app.vsX-monitor.left),float(OvClientY(app,y)+app.vsY-monitor.top)};
            return {float(x-app.camX-monitor.left),float(y-app.camY-monitor.top)};
        };
        auto a=coord(w->world.left,w->world.top), b=coord(w->world.right,w->world.bottom);
        D2D1_MATRIX_4X4_F projection{};
        if(room && !RoomWindowTransform(*it,w->world,projection)) continue;
        if (!room && (b.x<=bounds.left || a.x>=bounds.right || b.y<=bounds.top || a.y>=bounds.bottom ||
            (a.x>=work.left && b.x<=work.right && a.y>=work.top && b.y<=work.bottom))) continue;
        if (refresh) wanted.push_back(*it);
        auto image=images.find(*it);
        if (image==images.end()) continue;
        DWORD pid=0; GetWindowThreadProcessId(*it,&pid);
        if (pid!=image->second.pid) continue;
        auto bitmap=image->second.bitmap.Get();
        auto sz=bitmap->GetPixelSize();
        RECT visible=VisWorld(*w);
        auto v=coord(visible.left,visible.top), u=coord(visible.right,visible.bottom);
        auto src=D2D1::RectF(float(w->vm.left),float(w->vm.top),float(sz.width)-w->vm.right,float(sz.height)-w->vm.bottom);
        auto dst=D2D1::RectF(v.x,v.y,u.x,u.y);
        if(room) {
            const D2D1_RECT_F local{float(w->vm.left),float(w->vm.top),
                float(w->world.right-w->world.left-w->vm.right),float(w->world.bottom-w->world.top-w->vm.bottom)};
            float depth=projection._44+projection._14*(local.left+local.right)*0.5f+
                        projection._24*(local.top+local.bottom)*0.5f;
            panels.push_back({*it,bitmap,local,src,projection,depth});
        } else ctx->DrawBitmap(bitmap,&dst,1,D2D1_INTERPOLATION_MODE_LINEAR,&src);
    }
    std::stable_sort(panels.begin(),panels.end(),[](const auto& a,const auto& b){return a.depth>b.depth;});
    for(const auto& panel:panels) {
        ctx->DrawBitmap(panel.bitmap,&panel.dst,1,D2D1_INTERPOLATION_MODE_LINEAR,&panel.src,&panel.projection);
        RoomWindowDrawn(panel.hwnd);
    }
    if (refresh) {
        std::erase_if(images,[&](const auto& e){return std::find(wanted.begin(),wanted.end(),e.first)==wanted.end();});
        worker->Request(std::move(wanted));
    }
}
#endif
