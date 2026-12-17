#pragma once

namespace machlator::linux_host {

// Installs the Linux host network provider (runtime/frameworks/host_net.hpp): libcurl.so.4 for HTTP(S) and
// libcrypto.so.3 for SecTrust X.509 chain verification. Opened at run time so the binary carries no extra link
// dependency; whichever library is absent leaves that side unset (the runtime reports no network / no trust check).
void init_host_net();

}  // namespace machlator::linux_host
