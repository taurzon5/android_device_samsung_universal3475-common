#include <openssl/ssl.h>

// gpsd was built against an OpenSSL that still had SSLv3; BoringSSL dropped it.
extern "C" const SSL_METHOD* SSLv3_client_method(void) {
    return TLS_client_method();
}
