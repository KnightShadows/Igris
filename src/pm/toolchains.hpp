#pragma once

namespace igris::pm {

// Fast ecosystem tool runners (auto-picks fastest installed binary):
//   igris js|npm <args...>   -> bun > pnpm > npm
//   igris py|pip|uv <args..> -> uv > pip
//   igris cpp|beru <args...> -> beru
//   igris rs|cargo <args...> -> cargo
int cmd_toolchain(const char* family, int argc, char** argv);

} // namespace igris::pm
