#include "PrintedWindowShot.hpp"

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <unistd.h>
#include <objc/message.h>
#include <objc/runtime.h>
#elif defined(_WIN32)
#include <windows.h>
#include <wx/image.h>
#include <wx/mstream.h>
#endif

namespace Slic3r {

#ifdef __APPLE__
std::string printed_window_jpeg(void* main_window)
{
    std::string out;
    // The main window itself. Before Dec 10 this took the front window of this app instead, and
    // with a small window open (a panel, a queue) the AI was shown a blank white picture.
    CGWindowID found = kCGNullWindowID;
    if (main_window != nullptr) {
        const long number = ((long (*)(id, SEL)) objc_msgSend)(static_cast<id>(main_window), sel_registerName("windowNumber"));
        if (number > 0)
            found = static_cast<CGWindowID>(number);
    }
    // No main window known: the front ordinary window that belongs to this app, if one is on screen.
    const int me = static_cast<int>(getpid());
    if (found == kCGNullWindowID)
    if (CFArrayRef windows = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID)) {
        for (CFIndex i = 0; i < CFArrayGetCount(windows) && found == kCGNullWindowID; ++i) {
            auto info = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(windows, i));
            int  pid = 0, layer = -1, number = 0;
            auto n_pid    = static_cast<CFNumberRef>(CFDictionaryGetValue(info, kCGWindowOwnerPID));
            auto n_layer  = static_cast<CFNumberRef>(CFDictionaryGetValue(info, kCGWindowLayer));
            auto n_number = static_cast<CFNumberRef>(CFDictionaryGetValue(info, kCGWindowNumber));
            auto bounds   = static_cast<CFDictionaryRef>(CFDictionaryGetValue(info, kCGWindowBounds));
            if (n_pid == nullptr || n_layer == nullptr || n_number == nullptr || bounds == nullptr)
                continue;
            CFNumberGetValue(n_pid, kCFNumberIntType, &pid);
            CFNumberGetValue(n_layer, kCFNumberIntType, &layer);
            CFNumberGetValue(n_number, kCFNumberIntType, &number);
            CGRect rect;
            if (pid != me || layer != 0 || !CGRectMakeWithDictionaryRepresentation(bounds, &rect) || rect.size.width < 200 || rect.size.height < 150)
                continue;
            found = static_cast<CGWindowID>(number);
        }
        CFRelease(windows);
    }
    if (found == kCGNullWindowID)
        return out;

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    CGImageRef image = CGWindowListCreateImage(CGRectNull, kCGWindowListOptionIncludingWindow, found,
                                               kCGWindowImageBoundsIgnoreFraming | kCGWindowImageNominalResolution);
#pragma clang diagnostic pop
    if (image == nullptr)
        return out;
    CFMutableDataRef      data = CFDataCreateMutable(kCFAllocatorDefault, 0);
    CGImageDestinationRef dest = data != nullptr ? CGImageDestinationCreateWithData(data, CFSTR("public.jpeg"), 1, nullptr) : nullptr;
    if (dest != nullptr) {
        const float     q       = 0.72f;
        CFNumberRef     quality = CFNumberCreate(kCFAllocatorDefault, kCFNumberFloatType, &q);
        const void*     keys[]  = {kCGImageDestinationLossyCompressionQuality};
        const void*     vals[]  = {quality};
        CFDictionaryRef props   = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        CGImageDestinationAddImage(dest, image, props);
        if (CGImageDestinationFinalize(dest))
            out.assign(reinterpret_cast<const char*>(CFDataGetBytePtr(data)), static_cast<size_t>(CFDataGetLength(data)));
        CFRelease(props);
        CFRelease(quality);
        CFRelease(dest);
    }
    if (data != nullptr)
        CFRelease(data);
    CGImageRelease(image);
    return out;
}
#elif defined(_WIN32)
std::string printed_window_jpeg(void* main_window)
{
    std::string out;
    HWND        hwnd = static_cast<HWND>(main_window);
    if (hwnd == nullptr || !IsWindowVisible(hwnd) || IsIconic(hwnd))
        return out;
    RECT rc;
    if (!GetClientRect(hwnd, &rc))
        return out;
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w < 200 || h < 150)
        return out;
    HDC     screen = GetDC(nullptr);
    HDC     mem    = CreateCompatibleDC(screen);
    HBITMAP bmp    = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ old    = SelectObject(mem, bmp);
    // PW_RENDERFULLCONTENT (2): also the parts drawn by the GPU, the 3D view and the web pages.
    const bool drawn = PrintWindow(hwnd, mem, PW_CLIENTONLY | 2) != FALSE;
    SelectObject(mem, old);
    if (drawn) {
        BITMAPINFO bi{};
        bi.bmiHeader.biSize        = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth       = w;
        bi.bmiHeader.biHeight      = -h; // top row first
        bi.bmiHeader.biPlanes      = 1;
        bi.bmiHeader.biBitCount    = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        std::string bgra(static_cast<size_t>(w) * h * 4, '\0');
        if (GetDIBits(mem, bmp, 0, h, bgra.data(), &bi, DIB_RGB_COLORS) == h) {
            wxImage img(w, h, false);
            unsigned char* rgb = img.GetData();
            for (size_t i = 0, n = static_cast<size_t>(w) * h; i < n; ++i) {
                rgb[i * 3]     = static_cast<unsigned char>(bgra[i * 4 + 2]);
                rgb[i * 3 + 1] = static_cast<unsigned char>(bgra[i * 4 + 1]);
                rgb[i * 3 + 2] = static_cast<unsigned char>(bgra[i * 4]);
            }
            // One pixel per point, like the Mac: a scaled display is brought back to 100%.
            const UINT dpi = GetDpiForWindow(hwnd);
            if (dpi > 96) {
                const int sw = w * 96 / static_cast<int>(dpi), sh = h * 96 / static_cast<int>(dpi);
                if (sw > 0 && sh > 0)
                    img.Rescale(sw, sh, wxIMAGE_QUALITY_HIGH);
            }
            img.SetOption(wxIMAGE_OPTION_QUALITY, 72);
            wxMemoryOutputStream jpeg;
            if (img.SaveFile(jpeg, wxBITMAP_TYPE_JPEG)) {
                out.resize(static_cast<size_t>(jpeg.GetLength()));
                jpeg.CopyTo(out.data(), out.size());
            }
        }
    }
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return out;
}
#else
std::string printed_window_jpeg(void*) { return {}; }
#endif

} // namespace Slic3r
