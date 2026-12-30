# cmake -DCSS=... -DJS=... -DOUT=... -P embed.cmake
# Turns Bootstrap into byte arrays (MSVC limits string literals, not arrays). No Python.
function(embed name file)
  file(READ "${file}" hex HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
  file(APPEND "${OUT}" "static const unsigned char ${name}[] = {${bytes}0x00};\n")
endfunction()
file(WRITE "${OUT}" "// Generated from third_party and nznative/web. Do not edit.\n")
embed(nz_bootstrap_css "${CSS}")
embed(nz_bootstrap_js "${JS}")
embed(nz_konva_js "${KONVA}")
embed(nz_widgets_js "${WIDGETS}")
embed(nz_paint_js "${PAINT}")
