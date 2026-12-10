#include "PrintedWindowShot.hpp"

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <unistd.h>
#include <objc/message.h>
#include <objc/runtime.h>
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
#else
std::string printed_window_jpeg(void*) { return {}; }
#endif

} // namespace Slic3r
