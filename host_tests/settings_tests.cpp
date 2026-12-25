#include "adb_user_settings.h"
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
using namespace adb;
static void check(bool b, const char *what) {
  if (!b)
    throw std::runtime_error(std::string("settings test failed: ") + what);
}
int main() {
  // Defaults stay compatible with Kconfig and the original Shell presets.
  check(std::string(kDefaultApSsid) == "esp32-adb", "default SSID");
  check(std::string(kDefaultApPassword) == "12345678", "default password");
  check(is_valid_ap_ssid(kDefaultApSsid), "default SSID valid");
  check(is_valid_ap_password(kDefaultApPassword), "default password valid");
  check(kQuickCommandSlots == 5, "five quick command slots");
  check(sizeof(kDefaultQuickCommands) / sizeof(kDefaultQuickCommands[0]) ==
            kQuickCommandSlots,
        "five default commands");
  check(kDefaultQuickCommands[0] == std::string("getprop ro.product.model"),
        "first default command");
  check(kDefaultQuickCommands[1] ==
            std::string("getprop ro.build.version.release"),
        "second default command");
  check(kDefaultQuickCommands[2] == std::string("pm list packages"),
        "third default command");
  check(kDefaultQuickCommands[3] ==
            std::string("settings get secure authentication_state"),
        "fourth default command");
  check(kDefaultQuickCommands[4] == std::string("id"), "last default command");
  for (size_t i = 0; i < kQuickCommandSlots; ++i)
    check(is_valid_quick_command(kDefaultQuickCommands[i]),
          "default command valid");

  // SSID boundaries and character set.
  check(!is_valid_ap_ssid(""), "empty SSID");
  check(!is_valid_ap_ssid(" "), "single space SSID");
  check(!is_valid_ap_ssid("        "), "all space SSID");
  check(!is_valid_ap_ssid(" abc"), "leading space SSID");
  check(!is_valid_ap_ssid("abc "), "trailing space SSID");
  check(is_valid_ap_ssid("a"), "one-byte SSID");
  check(is_valid_ap_ssid(std::string(32, 'a')), "32-byte SSID");
  check(!is_valid_ap_ssid(std::string(33, 'a')), "33-byte SSID");
  check(is_valid_ap_ssid("my hotspot 2"), "SSID with internal space");
  check(is_valid_ap_ssid("~"), "highest printable ASCII SSID");
  check(!is_valid_ap_ssid("ab\n"), "SSID with newline");
  check(!is_valid_ap_ssid("ab\t"), "SSID with tab");
  check(!is_valid_ap_ssid(std::string("ab") + '\x1f'),
        "SSID with 0x1F control char");
  check(!is_valid_ap_ssid(std::string("ab") + '\x7f'), "SSID with DEL");
  check(!is_valid_ap_ssid(std::string("ab") + '\0'), "SSID with NUL");
  check(!is_valid_ap_ssid("caf\xc3\xa9"), "SSID with non-ASCII e-acute");
  check(!is_valid_ap_ssid("\xe7\x83\xad\xe7\x82\xb9"), "SSID with Chinese");

  // Password boundaries (WPA2: 8..63 printable ASCII).
  check(!is_valid_ap_password(""), "empty password");
  check(!is_valid_ap_password("1234567"), "7-byte password");
  check(is_valid_ap_password("12345678"), "8-byte password");
  check(is_valid_ap_password(std::string(63, 'x')), "63-byte password");
  check(!is_valid_ap_password(std::string(64, 'x')), "64-byte password");
  check(!is_valid_ap_password(std::string(8, ' ')), "all-space password");
  check(is_valid_ap_password("pass word"), "password with internal space");
  check(!is_valid_ap_password("pass\nword"), "password with newline");
  check(!is_valid_ap_password("pass\tword"), "password with tab");
  check(!is_valid_ap_password(std::string("pass") + '\0' + "word"),
        "password with NUL");
  check(!is_valid_ap_password("pass" "\x7f" "word"), "password with DEL");
  check(!is_valid_ap_password("\x1f" "1234567"),
        "password with 0x1F control char");
  check(is_valid_ap_password(" 12345678"), "password allows leading space");
  check(is_valid_ap_password("12345678 "), "password allows trailing space");
  check(!is_valid_ap_password("pass\xc3\xa9word"), "password with e-acute");
  check(!is_valid_ap_password("\xe5\xaf\x86\xe7\xa0\x81\x31\x32\x33\x34"),
        "password with Chinese");

  // Quick commands: allow '-' prefix, reject control/non-ASCII/overlong.
  check(!is_valid_quick_command(""), "empty command");
  check(!is_valid_quick_command("   "), "whitespace-only command");
  check(!is_valid_quick_command("\t"), "tab-only command");
  check(is_valid_quick_command("-la"), "command with leading dash");
  check(is_valid_quick_command("getprop ro.product.model"), "default command");
  check(is_valid_quick_command("echo $? | head -n 1"), "shell punctuation");
  check(is_valid_quick_command(std::string(64, 'a')), "64-byte command");
  check(!is_valid_quick_command(std::string(65, 'a')), "65-byte command");
  check(!is_valid_quick_command("id\n"), "command with newline");
  check(!is_valid_quick_command("id\r"), "command with CR");
  check(!is_valid_quick_command("id\t"), "command with tab");
  check(!is_valid_quick_command(std::string("id") + '\0'), "command with NUL");
  check(!is_valid_quick_command(std::string("id") + '\x7f'),
        "command with DEL");
  check(!is_valid_quick_command("id \xc3\xa9"), "command with e-acute");
  check(!is_valid_quick_command("\xe5\x91\xbd\xe4\xbb\xa4"),
        "command with Chinese");

  // format/parse round trip and NVS size bound.
  std::vector<std::string> defaults(kDefaultQuickCommands,
                                    kDefaultQuickCommands + kQuickCommandSlots);
  std::string encoded = format_quick_commands(defaults);
  auto decoded = parse_quick_commands(encoded);
  check(decoded == defaults, "default command round trip");
  check(encoded.size() < 4000, "encoded value fits NVS");

  std::vector<std::string> mixed = {
      "  id  ", "", "bad\ncmd", std::string(65, 'z'), "-la", "pm list packages",
      "-la", "getprop ro.product.model", "settings get secure x"};
  std::string mixed_enc = format_quick_commands(mixed);
  check(std::count(mixed_enc.begin(), mixed_enc.end(), '\n') == 4,
        "format trims, deduplicates and caps at five slots");
  auto mixed_dec = parse_quick_commands(mixed_enc);
  check(mixed_dec.size() == 5, "parse(format(v)) keeps all distinct commands");
  check(mixed_dec[0] == "id", "format trims and skips invalid entries");
  check(mixed_dec[1] == "-la", "format allows leading dash");
  check(mixed_dec[2] == "pm list packages", "format third valid command");
  check(mixed_dec[3] == "getprop ro.product.model", "format fourth command");
  check(mixed_dec[4] == "settings get secure x",
        "fifth distinct command is not lost to duplication");
  check(format_quick_commands(mixed_dec) == mixed_enc,
        "format(parse(format(v))) is idempotent");

  std::vector<std::string> six = {"a", "b", "a", "c", "d", "e"};
  std::string six_enc = format_quick_commands(six);
  check(six_enc == "a\nb\nc\nd\ne", "dedup happens before five-slot cap");
  check(parse_quick_commands(six_enc) ==
            std::vector<std::string>({"a", "b", "c", "d", "e"}),
        "parse(format(v)) equals canonical format");
  check(format_quick_commands(parse_quick_commands(six_enc)) == six_enc,
        "format(parse(s)) is idempotent");
  check(format_quick_commands({"  id  ", "id", "-la", "  -la "}) ==
            "id\n-la",
        "format trims and deduplicates whitespace variants");
  check(format_quick_commands({}).empty(), "format empty vector");
  check(!is_duplicate_quick_command(defaults, 0, "  " + defaults[0] + "  "),
        "same slot trim is not a duplicate");
  check(is_duplicate_quick_command(defaults, 4, "  " + defaults[0] + "  "),
        "duplicate of another slot detected");
  check(!is_duplicate_quick_command(defaults, 4, "new command"),
        "unique command accepted");

  std::string raw =
      "\n  \nid\r\n\n" + std::string(65, 'q') + "\nid\n-l\n\t\n" +
      "getprop ro.build.version.release\npm list packages\nid\n";
  auto parsed = parse_quick_commands(raw);
  check(parsed.size() == 4, "parse drops empty/invalid/overlong/duplicate");
  check(parsed[0] == "id", "parse trims CRLF");
  check(parsed[1] == "-l", "parse keeps leading dash");
  check(parsed[2] == "getprop ro.build.version.release", "parse third");
  check(parsed[3] == "pm list packages", "parse fourth");
  check(parse_quick_commands(raw, 2).size() == 2, "parse max_count");
  check(parse_quick_commands(raw, 0).empty(), "parse max_count zero");
  check(parse_quick_commands("").empty(), "parse empty string");

  std::vector<std::string> worst;
  for (size_t i = 0; i < kQuickCommandSlots; ++i)
    worst.push_back(std::to_string(i) + std::string(63, 'a'));
  std::string worst_enc = format_quick_commands(worst);
  check(worst_enc.size() == kQuickCommandSlots * 64 + kQuickCommandSlots - 1,
        "maximum encoded size");
  check(worst_enc.size() < 4000, "maximum encoded value fits NVS");
  check(parse_quick_commands(worst_enc) == worst, "maximum round trip");
  std::cout << "settings_tests OK\n";
  return 0;
}
