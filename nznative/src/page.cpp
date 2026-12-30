#include "page.hpp"
#include "bootstrap_assets.h"
#include <cstring>
#include <utility>

namespace nz::page {
static void replace_once(std::string& page, const char* marker, const std::string& value) {
    const auto at = page.find(marker);
    if (at != std::string::npos) page.replace(at, std::strlen(marker), value);
}
static const char* text(const unsigned char* bytes) { return reinterpret_cast<const char*>(bytes); }

std::string expand(const char* html) {
    std::string page = html ? html : "";
    replace_once(page, "<!--nz:bootstrap-css-->", std::string("<style>") + text(nz_bootstrap_css) + "</style>");
    replace_once(page, "<!--nz:bootstrap-js-->", std::string("<script>") + text(nz_bootstrap_js) + "</script>");
    for (const auto& [marker, code] : {std::pair{"<!--nz:konva-js-->", nz_konva_js},
                                       std::pair{"<!--nz:widgets-js-->", nz_widgets_js},
                                       std::pair{"<!--nz:paint-js-->", nz_paint_js}})
        replace_once(page, marker, std::string("<script>") + text(code) + "</script>");
    return page;
}

// NZ -> page: data-nz="key" (textContent), <tbody data-nz-rows="k"> (one row per element).
// page -> NZ: data-nz-send="cmd" on a button sends {cmd, <name>: value of each input[name] in its
// [data-nz-form]}. Custom scripts can use window.nz.send(obj) and window.nz.on(fn).
static const char* binder = R"JS(<script>
(() => {
  const listeners = [];
  const render = () => {
    document.querySelectorAll('[data-nz]').forEach(e => e.textContent = NZ[e.dataset.nz] ?? '');
    document.querySelectorAll('[data-nz-rows]').forEach(body => {
      body.replaceChildren();
      for (const row of NZ[body.dataset.nzRows] ?? []) {
        const tr = body.insertRow();
        for (const v of Object.values(row)) tr.insertCell().textContent = v;
      }
    });
  };
  window.nz = {
    send(message) {
      const text = JSON.stringify(message);
      if (window.chrome && window.chrome.webview) window.chrome.webview.postMessage(text);
      else window.webkit.messageHandlers.nz.postMessage(text);
    },
    on(fn) { listeners.push(fn); },
    receive(text) {
      const update = JSON.parse(text);
      Object.assign(NZ, update);
      render();
      listeners.forEach(fn => fn(update));
    }
  };
  document.addEventListener('DOMContentLoaded', () => {
    window.NZ = JSON.parse(document.getElementById('nz-data').textContent);
    render();
  });
  document.addEventListener('click', event => {
    const button = event.target.closest('[data-nz-send]');
    if (!button) return;
    const message = { cmd: button.dataset.nzSend };
    const form = button.closest('[data-nz-form]');
    if (form) {
      const inputs = [...form.querySelectorAll('input[name]')];
      if (!inputs.every(i => i.reportValidity())) return;
      for (const i of inputs)
        message[i.name] = i.type === 'number' ? Math.trunc(Number(i.value)) : i.value;
      inputs.forEach(i => i.value = '');
    }
    window.nz.send(message);
  });
})();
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
    else {
        // no marker: window.nz must exist before the first script of the page runs
        const auto script = page.find("<script");
        if (script != std::string::npos) page.insert(script, block);
        else page += block;
    }
    return page;
}
}
