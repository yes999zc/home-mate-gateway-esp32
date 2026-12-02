#!/usr/bin/env python3
"""Host C++ unit test for SoftAP provisioning form decoding and validation."""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent.parent

HARNESS_CPP = r"""
#include <cassert>
#include <iostream>
#include <string>

#include "net/provisioning_parse.h"

int main() {
    // 1. UrlDecode handles +, %XX, and strips %00 / raw NUL bytes
    assert(hm::UrlDecode("Home+WiFi%21") == "Home WiFi!");
    assert(hm::UrlDecode("abc%00def") == "abcdef");
    std::string with_raw_nul("xy", 2);
    with_raw_nul.push_back('\0');
    with_raw_nul.append("zw");
    assert(hm::UrlDecode(with_raw_nul) == "xyzw");
    assert(hm::UrlDecode("percent%2") == "percent%2");

    // 2. ParseFormField extracts decoded keys cleanly
    const std::string body = "ssid=My+Home%00&psk=pass%231234&host=203.0.113.10&core_port=8932&token=hm1_tok";
    assert(hm::ParseFormField(body, "ssid") == "My Home");
    assert(hm::ParseFormField(body, "psk") == "pass#1234");
    assert(hm::ParseFormField(body, "host") == "203.0.113.10");
    assert(hm::ParseFormField(body, "core_port") == "8932");
    assert(hm::ParseFormField(body, "token") == "hm1_tok");
    assert(hm::ParseFormField(body, "missing").empty());

    // 3. ParsePortString enforces 1..65535
    uint16_t port = 0;
    assert(hm::ParsePortString("8932", &port) && port == 8932);
    assert(hm::ParsePortString("1", &port) && port == 1);
    assert(hm::ParsePortString("65535", &port) && port == 65535);
    assert(!hm::ParsePortString("0", &port));
    assert(!hm::ParsePortString("65536", &port));
    assert(!hm::ParsePortString("999999", &port));
    assert(!hm::ParsePortString("-1", &port));
    assert(!hm::ParsePortString("89a", &port));
    assert(!hm::ParsePortString("", &port));

    // 4. ValidateProvisioningFields accepts valid bounds and rejects overflows/control/injection
    assert(hm::ValidateProvisioningFields("MyHome", "secretpass", "203.0.113.10", "hm1_abc", "你好小智") == nullptr);
    assert(hm::ValidateProvisioningFields(std::string(32, 'a'), std::string(64, 'b'), "", "", "") == nullptr);

    assert(hm::ValidateProvisioningFields("", "secretpass", "", "", "") != nullptr);
    assert(hm::ValidateProvisioningFields(std::string(33, 'a'), "secretpass", "", "", "") != nullptr);
    assert(hm::ValidateProvisioningFields("Home\r\n", "secretpass", "", "", "") != nullptr);
    assert(hm::ValidateProvisioningFields("Home", std::string(65, 'p'), "", "", "") != nullptr);
    assert(hm::ValidateProvisioningFields("Home", "pass\nword", "", "", "") != nullptr);
    assert(hm::ValidateProvisioningFields("Home", "secretpass", std::string(129, 'h'), "", "") != nullptr);
    assert(hm::ValidateProvisioningFields("Home", "secretpass", "203.0.113.10/evil", "", "") != nullptr);
    assert(hm::ValidateProvisioningFields("Home", "secretpass", "bad host", "", "") != nullptr);
    assert(hm::ValidateProvisioningFields("Home", "secretpass", "user@host", "", "") != nullptr);
    assert(hm::ValidateProvisioningFields("Home", "secretpass", "203.0.113.10", std::string(257, 't'), "") != nullptr);
    assert(hm::ValidateProvisioningFields("Home", "secretpass", "203.0.113.10", "tok\r\nX-Inject: 1", "") != nullptr);
    assert(hm::ValidateProvisioningFields("Home", "secretpass", "203.0.113.10", "hm1_ok", std::string(65, 'k')) != nullptr);
    assert(hm::ValidateProvisioningFields("Home", "secretpass", "203.0.113.10", "hm1_ok", "kw\x07") != nullptr);

    std::cout << "test_provisioning_parse: ALL PASSED\n";
    return 0;
}
"""


def main() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "test_provisioning_parse.cc"
        exe = Path(tmp) / "test_provisioning_parse"
        src.write_text(HARNESS_CPP, encoding="utf-8")
        subprocess.run(
            [
                "c++",
                "-std=c++17",
                "-Wall",
                "-Wextra",
                "-Werror",
                f"-I{ROOT / 'main'}",
                str(src),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
