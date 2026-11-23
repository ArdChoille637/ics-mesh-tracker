#pragma once
#include <cstddef>

// HTML-escape untrusted text before splicing it into a page.
//
// ICS-214 entries (and the ICS-201/205 fields) are free text that arrives over
// an UNAUTHENTICATED radio link — any ESP-NOW/BLE device in range can author
// one — and the captive portal used to concatenate it straight into HTML, so
// `<script>` in a log line ran on every phone that opened the portal. Escape at
// the point of output (never on ingest: the stored text must stay verbatim).
//
// A template over the string type so the exact same code serves Arduino `String`
// on the node and `std::string` in the host tests (firmware/host_tests/). Needs
// only length(), operator[], reserve(), and += for `const char*` / `char`.
namespace icsmesh {

template <typename Str>
Str htmlEscape(const Str& in) {
  Str out;
  out.reserve(in.length() + in.length() / 8 + 8);
  for (size_t i = 0; i < static_cast<size_t>(in.length()); i++) {
    const char c = in[i];
    switch (c) {
      case '&':  out += "&amp;";  break;
      case '<':  out += "&lt;";   break;
      case '>':  out += "&gt;";   break;
      case '"':  out += "&quot;"; break;
      case '\'': out += "&#39;";  break;
      default:   out += c;        break;
    }
  }
  return out;
}

}  // namespace icsmesh
