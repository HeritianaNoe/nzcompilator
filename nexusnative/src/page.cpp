#include "page.hpp"
#include "bootstrap_assets.h"
#include <cstring>

namespace nexus::page {
static void replace_once(std::string& page, const char* marker, const std::string& value) {
    const auto at = page.find(marker);
    if (at != std::string::npos) page.replace(at, std::strlen(marker), value);
}
static const char* text(const unsigned char* bytes) { return reinterpret_cast<const char*>(bytes); }

std::string expand(const char* html) {
    std::string page = html ? html : "";
    replace_once(page, "<!--nz:bootstrap-css-->", std::string("<style>") + text(nz_bootstrap_css) + "</style>");
    replace_once(page, "<!--nz:bootstrap-js-->", std::string("<script>") + text(nz_bootstrap_js) + "</script>");
    return page;
}

// data-nz="key"            -> textContent = NZ.key
// <tbody data-nz-rows="k"> -> one <tr> per element of NZ.k, one <td> per field
static const char* binder = R"JS(<script>
document.addEventListener('DOMContentLoaded', () => {
  window.NZ = JSON.parse(document.getElementById('nz-data').textContent);
  document.querySelectorAll('[data-nz]').forEach(e => e.textContent = NZ[e.dataset.nz] ?? '');
  document.querySelectorAll('[data-nz-rows]').forEach(body => {
    for (const row of NZ[body.dataset.nzRows] ?? []) {
      const tr = body.insertRow();
      for (const v of Object.values(row)) tr.insertCell().textContent = v;
    }
  });
});
</script>)JS";

std::string with_data(const char* html, const char* json) {
    std::string safe;
    for (const char* p = json && *json ? json : "{}"; *p; ++p) {
        if (*p == '<') safe += "\\u003c";   // data can never close the <script> element
        else safe += *p;
    }
    const std::string block = "<script type=\"application/json\" id=\"nz-data\">" + safe + "</script>" + binder;
    std::string page = html ? html : "";
    const char* marker = "<!--nz:data-->";
    if (page.find(marker) != std::string::npos) replace_once(page, marker, block);
    else page += block;
    return page;
}
}
