#include "PrintedKeychain.hpp"

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#endif

namespace Slic3r {

#ifdef __APPLE__
namespace {

const char* const SERVICE = "studio.print3d.desktop";

// A query naming one saved secret of printed's. The caller releases it.
CFMutableDictionaryRef query_for(const std::string& name)
{
    CFMutableDictionaryRef q = CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFStringRef service = CFStringCreateWithCString(kCFAllocatorDefault, SERVICE, kCFStringEncodingUTF8);
    CFStringRef account = CFStringCreateWithCString(kCFAllocatorDefault, name.c_str(), kCFStringEncodingUTF8);
    CFDictionarySetValue(q, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(q, kSecAttrService, service);
    CFDictionarySetValue(q, kSecAttrAccount, account);
    CFRelease(service);
    CFRelease(account);
    return q;
}

} // namespace

bool printed_secret_set(const std::string& name, const std::string& value)
{
    if (name.empty() || value.empty())
        return false;
    CFMutableDictionaryRef q = query_for(name);
    SecItemDelete(q);
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(value.data()), static_cast<CFIndex>(value.size()));
    CFDictionarySetValue(q, kSecValueData, data);
    const OSStatus status = SecItemAdd(q, nullptr);
    CFRelease(data);
    CFRelease(q);
    if (status != errSecSuccess)
        return false;
    // Only trust it once it reads back the same.
    std::string back;
    return printed_secret_get(name, back) && back == value;
}

bool printed_secret_get(const std::string& name, std::string& value)
{
    if (name.empty())
        return false;
    CFMutableDictionaryRef q = query_for(name);
    CFDictionarySetValue(q, kSecReturnData, kCFBooleanTrue);
    CFDictionarySetValue(q, kSecMatchLimit, kSecMatchLimitOne);
    CFTypeRef      found  = nullptr;
    const OSStatus status = SecItemCopyMatching(q, &found);
    CFRelease(q);
    if (status != errSecSuccess || found == nullptr)
        return false;
    CFDataRef data = static_cast<CFDataRef>(found);
    value.assign(reinterpret_cast<const char*>(CFDataGetBytePtr(data)), static_cast<size_t>(CFDataGetLength(data)));
    CFRelease(found);
    return !value.empty();
}

void printed_secret_forget(const std::string& name)
{
    if (name.empty())
        return;
    CFMutableDictionaryRef q = query_for(name);
    SecItemDelete(q);
    CFRelease(q);
}
#else
bool printed_secret_set(const std::string&, const std::string&) { return false; }
bool printed_secret_get(const std::string&, std::string&) { return false; }
void printed_secret_forget(const std::string&) {}
#endif

} // namespace Slic3r
