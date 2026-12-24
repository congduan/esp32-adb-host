#include "adb_actions.h"
#include <iostream>
#include <stdexcept>
#include <string>
using namespace adb;
static void check(bool b, const char *what) {
  if (!b)
    throw std::runtime_error(std::string("actions test failed: ") + what);
}
static void check_cmd(bool ok, const std::string &cmd,
                      bool expect_ok, const std::string &expect) {
  check(ok == expect_ok, "builder return value");
  check(cmd == expect, "builder command text");
}
int main() {
  // trim / parse_exit
  check(trim("  a b \t\r\n") == "a b", "trim whitespace");
  check(trim("") == "", "trim empty");
  check(parse_exit("0") == 0, "parse_exit zero");
  check(parse_exit(" 255 ") == 255, "parse_exit 255");
  check(parse_exit("12a") == -1, "parse_exit trailing");
  check(parse_exit("") == -1, "parse_exit empty");
  check(parse_exit("-1") == -1, "parse_exit negative");
  check(parse_exit("999999999") == -1, "parse_exit overflow");

  // Package names
  check(is_valid_package_name("com.example.app"), "valid package");
  check(is_valid_package_name("a.b"), "short package");
  check(is_valid_package_name("com.example_app2.x"), "underscore package");
  check(!is_valid_package_name(""), "empty package");
  check(!is_valid_package_name("single"), "no dot");
  check(!is_valid_package_name("com.example app"), "space package");
  check(!is_valid_package_name("com.example;rm"), "semicolon package");
  check(!is_valid_package_name("com.$(id)"), "subshell package");
  check(!is_valid_package_name("com.\"x\""), "quote package");
  check(!is_valid_package_name("com..app"), "double dot package");
  check(!is_valid_package_name("com.app."), "trailing dot package");
  check(!is_valid_package_name("1com.app"), "digit start package");
  check(is_valid_package_name("com.1app"), "segment digit after dot");
  check(!is_valid_package_name(std::string("com.") + std::string(253, 'a')),
        "too long package");
  check(is_valid_package_name(std::string("com.") + std::string(251, 'a')),
        "max length package");
  check(!is_valid_package_name("com.app\n"), "newline package");
  check(!is_valid_package_name("com.app/.."), "slash package");
  check(!is_valid_package_name("com.app;echo"), "injection package");
  check(!is_valid_package_name("com.app\r"), "carriage return package");
  check(!is_valid_package_name("com.app\t"), "tab package");
  check(!is_valid_package_name("com.app`id"), "backtick package");
  check(!is_valid_package_name("com.app|id"), "pipe package");
  check(!is_valid_package_name("com.app&id"), "ampersand package");
  check(!is_valid_package_name("com.app>out"), "redirect out package");
  check(!is_valid_package_name("com.app<in"), "redirect in package");
  check(!is_valid_package_name("com.app*"), "glob star package");
  check(!is_valid_package_name("com.app?"), "glob question package");
  check(!is_valid_package_name("com.app[0]"), "glob bracket package");
  check(!is_valid_package_name("com.\x80"), "non-ascii byte package");
  check(!is_valid_package_name("com.应用"), "utf8 package");
  check(!is_valid_package_name(std::string("com.a\0;id", 9)),
        "embedded NUL package");

  std::string cmd;
  check_cmd(build_force_stop("com.example.app", cmd), cmd, true,
            "am force-stop com.example.app");
  cmd = "stale";
  check_cmd(build_force_stop("bad pkg", cmd), cmd, false, "");
  cmd = "stale";
  check_cmd(build_force_stop("com.app;id", cmd), cmd, false, "");
  cmd = "stale";
  check_cmd(build_force_stop(std::string("com.a\0;id", 9), cmd), cmd, false,
            "");

  // Settings namespace/key/value
  check(is_valid_settings_namespace("system"), "ns system");
  check(is_valid_settings_namespace("secure"), "ns secure");
  check(is_valid_settings_namespace("global"), "ns global");
  check(!is_valid_settings_namespace(""), "ns empty");
  check(!is_valid_settings_namespace("System"), "ns case");
  check(!is_valid_settings_namespace("system;id"), "ns injection");

  check(is_valid_settings_key("screen_brightness"), "key underscore");
  check(!is_valid_settings_key("a-b"), "key hyphen rejected");
  check(is_valid_settings_key("A1_.x"), "key allowed chars");
  check(!is_valid_settings_key(""), "key empty");
  check(!is_valid_settings_key("bad key"), "key space");
  check(!is_valid_settings_key("key;id"), "key semicolon");
  check(!is_valid_settings_key("key[0]"), "key brackets");
  check(!is_valid_settings_key("key\r"), "key carriage return");
  check(!is_valid_settings_key("key\t"), "key tab");
  check(!is_valid_settings_key("key`id"), "key backtick");
  check(!is_valid_settings_key("key|id"), "key pipe");
  check(!is_valid_settings_key("key&id"), "key ampersand");
  check(!is_valid_settings_key("key>out"), "key redirect out");
  check(!is_valid_settings_key("key<in"), "key redirect in");
  check(!is_valid_settings_key("key*"), "key glob star");
  check(!is_valid_settings_key("key?"), "key glob question");
  check(!is_valid_settings_key("key\x80"), "key non-ascii byte");
  check(!is_valid_settings_key("key应用"), "key utf8");
  check(!is_valid_settings_key(std::string("a\0b", 3)), "key embedded NUL");
  check(!is_valid_settings_key(std::string(65, 'a')), "key too long");
  check(is_valid_settings_key(std::string(64, 'a')), "key max length");

  check(is_valid_settings_value("128"), "value int");
  check(is_valid_settings_value("1.5"), "value decimal");
  check(is_valid_settings_value("aB_9.:-"), "value allowed chars");
  check(!is_valid_settings_value(""), "value empty");
  check(!is_valid_settings_value("a b"), "value space");
  check(!is_valid_settings_value("a'b"), "value quote");
  check(!is_valid_settings_value("a;b"), "value semicolon");
  check(!is_valid_settings_value("$HOME"), "value dollar");
  check(!is_valid_settings_value("a\\b"), "value backslash");
  check(!is_valid_settings_value("a\nb"), "value newline");
  check(!is_valid_settings_value("a\rb"), "value carriage return");
  check(!is_valid_settings_value("a\tb"), "value tab");
  check(!is_valid_settings_value("a`b"), "value backtick");
  check(!is_valid_settings_value("a|b"), "value pipe");
  check(!is_valid_settings_value("a&b"), "value ampersand");
  check(!is_valid_settings_value("a>b"), "value redirect out");
  check(!is_valid_settings_value("a<b"), "value redirect in");
  check(!is_valid_settings_value("a*b"), "value glob star");
  check(!is_valid_settings_value("a?b"), "value glob question");
  check(!is_valid_settings_value("a[0]"), "value brackets");
  check(!is_valid_settings_value("a\x80" "b"), "value non-ascii byte");
  check(!is_valid_settings_value("a应用b"), "value utf8");
  check(!is_valid_settings_value(std::string("a\0b", 3)),
        "value embedded NUL");
  check(!is_valid_settings_value(std::string(65, '1')), "value too long");
  check(is_valid_settings_value(std::string(64, '1')), "value max length");

  check_cmd(build_settings_get("system", "screen_brightness", cmd), cmd, true,
            "settings get system screen_brightness");
  check_cmd(build_settings_get("bad", "screen_brightness", cmd), cmd, false,
            "");
  check_cmd(build_settings_get("system", "bad key", cmd), cmd, false, "");
  check_cmd(build_settings_put("secure", "mock_location", "0", cmd), cmd, true,
            "settings put secure mock_location 0");
  check_cmd(build_settings_put("global", "auto_time", "1;id", cmd), cmd, false,
            "");
  check_cmd(build_settings_put("bad", "mock_location", "0", cmd), cmd, false,
            "");
  check_cmd(build_settings_put("secure", "bad-key", "0", cmd), cmd, false, "");
  check_cmd(build_settings_put("secure", "mock_location",
                               std::string("0\0;id", 5), cmd),
            cmd, false, "");
  check_cmd(build_settings_delete("global", "auto_time", cmd), cmd, true,
            "settings delete global auto_time");
  check_cmd(build_settings_delete("system", "bad key", cmd), cmd, false, "");
  check_cmd(build_settings_delete("bad", "auto_time", cmd), cmd, false, "");

  // getprop keys
  check(is_valid_prop_key("ro.product.model"), "prop key dot");
  check(is_valid_prop_key("ro.foo-bar"), "prop key hyphen");
  check(is_valid_prop_key("_ro.foo"), "prop key leading underscore");
  check(is_valid_prop_key("1ro.foo"), "prop key leading digit");
  check(!is_valid_prop_key(""), "prop key empty");
  check(!is_valid_prop_key("ro.product model"), "prop key space");
  check(!is_valid_prop_key("ro.product;id"), "prop key semicolon");
  check(!is_valid_prop_key("ro.$(id)"), "prop key subshell");
  check(!is_valid_prop_key("ro.foo[0]"), "prop key bracket");
  check(!is_valid_prop_key("ro.foo]"), "prop key close bracket");
  check(!is_valid_prop_key("-ro.foo"), "prop key leading hyphen");
  check(!is_valid_prop_key(".ro.foo"), "prop key leading dot");
  check(!is_valid_prop_key("ro.foo\r"), "prop key carriage return");
  check(!is_valid_prop_key("ro.foo\t"), "prop key tab");
  check(!is_valid_prop_key("ro.foo`id"), "prop key backtick");
  check(!is_valid_prop_key("ro.foo|id"), "prop key pipe");
  check(!is_valid_prop_key("ro.foo&id"), "prop key ampersand");
  check(!is_valid_prop_key("ro.foo>out"), "prop key redirect out");
  check(!is_valid_prop_key("ro.foo<in"), "prop key redirect in");
  check(!is_valid_prop_key("ro.foo*"), "prop key glob star");
  check(!is_valid_prop_key("ro.foo?"), "prop key glob question");
  check(!is_valid_prop_key("ro.foo\x80"), "prop key non-ascii byte");
  check(!is_valid_prop_key("ro.应用"), "prop key utf8");
  check(!is_valid_prop_key(std::string("ro.a\0b", 6)),
        "prop key embedded NUL");
  check(!is_valid_prop_key(std::string(65, 'a')), "prop key too long");
  check_cmd(build_getprop("ro.product.model", cmd), cmd, true,
            "getprop ro.product.model");
  check_cmd(build_getprop("ro.bad key", cmd), cmd, false, "");
  check_cmd(build_getprop("ro.foo[0]", cmd), cmd, false, "");
  check_cmd(build_getprop("-ro.foo", cmd), cmd, false, "");

  // Device info key list is non-empty and valid.
  check(kDeviceInfoKeyCount >= 5, "device info key count");
  for (size_t i = 0; i < kDeviceInfoKeyCount; ++i)
    check(is_valid_prop_key(kDeviceInfoKeys[i]), "device info key valid");

  // parse_packages
  auto p = parse_packages(
      "\npackage:com.b.app\r\n  package:com.a.app  \n"
      "package:com.a.app\nnot-a-package\npackage:com.bad pkg\n"
      "package:com.c.app\n");
  check(p.packages.size() == 3, "packages count/dedupe");
  check(p.packages[0] == "com.b.app", "packages order first");
  check(p.packages[1] == "com.a.app", "packages order second");
  check(p.packages[2] == "com.c.app", "packages order third");
  check(!p.truncated, "packages not truncated");

  auto empty = parse_packages("");
  check(empty.packages.empty() && !empty.truncated, "packages empty");

  std::string many;
  for (int i = 0; i < 6; ++i)
    many += "package:com.example.p" + std::to_string(i) + "\n";
  auto limited = parse_packages(many, 3);
  check(limited.packages.size() == 3, "packages limit count");
  check(limited.truncated, "packages limit truncated");
  check(limited.packages[2] == "com.example.p2", "packages limit last");

  std::string over;
  for (int i = 0; i < 513; ++i)
    over += "package:com.example.q" + std::to_string(i) + "\n";
  auto capped = parse_packages(over);
  check(capped.packages.size() == kMaxPackages, "packages default cap count");
  check(capped.truncated, "packages default cap truncated");

  // parse_key_values
  auto kv = parse_key_values(
      "ro.product.model=Pixel 7\n"
      "\n"
      "ro.build.version.release 13\n"
      "ro.foo = bar baz\n"
      "ro.empty =\n"
      "no-delimiter-line\n"
      "=missing-key\n"
      "  ro.sdk 34  \n");
  check(kv.size() == 5, "kv count");
  check(kv[0].first == "ro.product.model" && kv[0].second == "Pixel 7",
        "kv equals split");
  check(kv[1].first == "ro.build.version.release" && kv[1].second == "13",
        "kv whitespace split");
  check(kv[2].first == "ro.foo" && kv[2].second == "bar baz",
        "kv spaced equals");
  check(kv[3].first == "ro.empty" && kv[3].second.empty(), "kv empty value");
  check(kv[4].first == "ro.sdk" && kv[4].second == "34", "kv last pair");
  check(parse_key_values("no-delimiter-line\n").empty(),
        "kv skips line without separator");
  check(parse_key_values("\n  \n").empty(), "kv skips blank lines");

  std::cout << "action validation, command builders, output parsers: PASS\n";
}
