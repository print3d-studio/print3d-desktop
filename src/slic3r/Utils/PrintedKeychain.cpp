#include "PrintedKeychain.hpp"

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#elif defined(_WIN32)
#include <windows.h>
#include <wincred.h>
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
#elif defined(_WIN32)
// Windows Credential Manager, one generic credential per secret, readable only by this Windows user.
namespace {

std::wstring target_for(const std::string& name)
{
    const std::string utf8 = "studio.print3d.desktop/" + name;
    const int         n    = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring      out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), out.data(), n);
    return out;
}

} // namespace

bool printed_secret_set(const std::string& name, const std::string& value)
{
    std::wstring target = target_for(name);
    CREDENTIALW  cred{};
    cred.Type               = CRED_TYPE_GENERIC;
    cred.TargetName         = target.data();
    cred.CredentialBlobSize = static_cast<DWORD>(value.size());
    cred.CredentialBlob     = reinterpret_cast<LPBYTE>(const_cast<char*>(value.data()));
    cred.Persist            = CRED_PERSIST_LOCAL_MACHINE;
    wchar_t user[]          = L"PRINT3D";
    cred.UserName           = user;
    return CredWriteW(&cred, 0) != FALSE;
}

bool printed_secret_get(const std::string& name, std::string& value)
{
    const std::wstring target = target_for(name);
    PCREDENTIALW       cred   = nullptr;
    if (CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &cred) == FALSE || cred == nullptr)
        return false;
    value.assign(reinterpret_cast<const char*>(cred->CredentialBlob), cred->CredentialBlobSize);
    CredFree(cred);
    return true;
}

void printed_secret_forget(const std::string& name)
{
    const std::wstring target = target_for(name);
    CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0);
}
#else
bool printed_secret_set(const std::string&, const std::string&) { return false; }
bool printed_secret_get(const std::string&, std::string&) { return false; }
void printed_secret_forget(const std::string&) {}
#endif

} // namespace Slic3r
