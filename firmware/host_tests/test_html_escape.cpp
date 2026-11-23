// Host-side tests for htmlEscape (no Arduino/ESP32 needed).
// Build + run: firmware/host_tests/run.sh
#include <cstdio>
#include <string>
#include "../src/webportal/html_escape.h"

using namespace icsmesh;

static int g_fail = 0;
#define CHECK(cond)                                                          \
  do {                                                                       \
    if (!(cond)) {                                                           \
      std::printf("   FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);        \
      g_fail++;                                                              \
    }                                                                        \
  } while (0)

static void run(const char* name, void (*fn)()) {
  const int before = g_fail;
  fn();
  std::printf("%s %s\n", g_fail == before ? "ok  " : "FAIL", name);
}

static void test_plain_text_passthrough() {
  CHECK(htmlEscape(std::string("Crew 3 at the staging area, 0415")) == "Crew 3 at the staging area, 0415");
  CHECK(htmlEscape(std::string("")) == "");
}

static void test_each_special_char() {
  CHECK(htmlEscape(std::string("&")) == "&amp;");
  CHECK(htmlEscape(std::string("<")) == "&lt;");
  CHECK(htmlEscape(std::string(">")) == "&gt;");
  CHECK(htmlEscape(std::string("\"")) == "&quot;");
  CHECK(htmlEscape(std::string("'")) == "&#39;");
}

static void test_script_payload_is_neutralised() {
  const std::string e = htmlEscape(std::string("<script>alert(1)</script>"));
  CHECK(e == "&lt;script&gt;alert(1)&lt;/script&gt;");
  CHECK(e.find('<') == std::string::npos && e.find('>') == std::string::npos);
}

static void test_attribute_breakout_payload_is_neutralised() {
  const std::string e = htmlEscape(std::string("\"><img src=x onerror='alert(1)'>"));
  CHECK(e.find('<') == std::string::npos);
  CHECK(e.find('>') == std::string::npos);
  CHECK(e.find('"') == std::string::npos);
  CHECK(e.find('\'') == std::string::npos);
}

// Escape exactly once: an already-escaped string must not be left looking safe.
static void test_ampersand_escaped_first_no_double_decode() {
  CHECK(htmlEscape(std::string("&lt;")) == "&amp;lt;");
}

static void test_utf8_and_newlines_untouched() {
  const std::string s = "caf\xC3\xA9 \xE2\x80\x94 line1\nline2\ttab";
  CHECK(htmlEscape(s) == s);
}

int main() {
  run("plain_text_passthrough", test_plain_text_passthrough);
  run("each_special_char", test_each_special_char);
  run("script_payload_is_neutralised", test_script_payload_is_neutralised);
  run("attribute_breakout_payload_is_neutralised", test_attribute_breakout_payload_is_neutralised);
  run("ampersand_escaped_first_no_double_decode", test_ampersand_escaped_first_no_double_decode);
  run("utf8_and_newlines_untouched", test_utf8_and_newlines_untouched);
  std::printf("\n%s (%d failed checks)\n", g_fail ? "FAILED" : "all passed", g_fail);
  return g_fail ? 1 : 0;
}
