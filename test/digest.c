/* Fixed FIPS 202 inputs and Kiln encodings. No host word layout in a hash. */
#include <stdio.h>
#include <string.h>
#include <sqlite3.h>

void sha3_256(char out[65], const void *input, size_t length);

static int vector(const void *bytes, size_t n, const char *expected)
{
    char hash[65];
    sha3_256(hash, bytes, n);
    if (strcmp(hash, expected)) {
        fprintf(stderr, "SHA3-256 of %lu bytes: expected %s, got %s\n",
                (unsigned long)n, expected, hash);
        return 0;
    }
    return 1;
}

#define SAMPLE(s, h) vector(s, sizeof(s) - 1, h)

int main(void)
{
    unsigned char message[200];
    memset(message, 0xa3, sizeof(message));
    if (sqlite3_libversion_number() < 3008003 ||
        !SAMPLE("", "a7ffc6f8bf1ed76651c14756a061d662f580ff4de43b49fa82d80a4b80f8434a") ||
        !SAMPLE("abc", "3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532") ||
        !vector(message, sizeof(message),
                "79f38adec5c20307a98ef76e8324afbfd46cfd81b22e3973c65fa1bd9de31787") ||
        !SAMPLE("kiln-v1\ndef _ : Bool := true\n",
                "5c961bd560aacc8f494be12a924c1b15325b277ecb255053d6e9aa0860571cc7") ||
        !SAMPLE("kiln-type-v1\nBool\n",
                "1e2a77997ae8e83188f31b8081f23e14289797b7c9cec3e2f4d6555e9cdf562d") ||
        !SAMPLE("kiln-v1\ndef _ : Bool := #"
                "5c961bd560aacc8f494be12a924c1b15325b277ecb255053d6e9aa0860571cc7\n",
                "bc5dbe612937088a0255b3756f3c7af48b05cba62ead12a8125400347155af79"))
        return 1;
    puts("s4 SHA3-256: ok (6 fixed vectors)");
    return 0;
}
