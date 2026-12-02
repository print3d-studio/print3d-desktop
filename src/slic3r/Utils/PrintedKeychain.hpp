#ifndef slic3r_PrintedKeychain_hpp_
#define slic3r_PrintedKeychain_hpp_

#include <string>

namespace Slic3r {

// printed keeps the printer's access code in the system's own password store (the macOS
// Keychain) rather than in a file. Each call answers whether it worked; on a system without a
// store they all answer false and the caller keeps the code where it was.
bool printed_secret_set(const std::string& name, const std::string& value);
bool printed_secret_get(const std::string& name, std::string& value);
void printed_secret_forget(const std::string& name);

} // namespace Slic3r

#endif
