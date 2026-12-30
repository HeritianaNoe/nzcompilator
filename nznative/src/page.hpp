#pragma once
#include <string>
namespace nz::page {
// Replaces <!--nz:bootstrap-css--> and <!--nz:bootstrap-js--> with the embedded files.
std::string expand(const char* html);
// Also <!--nz:konva-js-->, <!--nz:widgets-js--> and <!--nz:paint-js-->.
// Replaces <!--nz:data--> (or appends) with the JSON data and its binder script.
std::string with_data(const char* html, const char* json);
}
