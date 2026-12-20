// Engine commands for the macOS build only; the iOS app does not contain them.
//
// The retail executable keeps id Tech's command system, without a console to type into. "cmd <text>" in
// the input script (input_script.cpp) queues a line here, which the game's main thread runs the next time
// it runs its own command buffer:
//
//   .peek <hex> [words]    print guest memory; a leading * follows a pointer first
//   .poke <hex> <hex>      store a word
//   .print on|off          show what the engine prints (the retail build discards it)
//   .starts                print the start points that "devMapStart <name>" opens
//   .ents                  print every entity of the map: its declaration, name and position
//   .where                 print the player's position
//   .cmds                  print every registered command with its help text
//   anything else          goes to the engine, for example "map <name>" or "god"
//
// Addresses belong to default.xex 0.0.0.1 (title 425307F4, media 32232F34).

#include "evilwithin_pch.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

REX_EXTERN(sub_82A06F00);  // the player of a slot
REX_EXTERN(sub_8261DA18);  // idCmdSystemLocal::AppendCommandText(text)

namespace {
std::mutex g_lock;
std::vector<std::string> g_commands;

bool Readable(uint32_t address) {
  return address % 4 == 0 && ((address >= 0x40000000 && address < 0x80000000) ||
                              (address >= 0x82000000 && address < 0x837E8000) ||
                              (address >= 0xA0000000 && address < 0xFFFF0000));
}

// "82770000", "*82770000+e0" or "**82770000+18+40": each * follows one pointer, after which the
// next offset is added. Returns 0 when a pointer on the way is not one.
uint32_t Resolve(uint8_t* base, const std::string& text) {
  size_t stars = text.find_first_not_of('*');
  if (stars == std::string::npos) return 0;
  std::istringstream parts(text.substr(stars));
  std::string part;
  uint32_t at = 0;
  for (size_t i = 0; std::getline(parts, part, '+'); ++i) {
    if (i > 0 && i <= stars) {
      if (!Readable(at)) return 0;
      at = REX_LOAD_U32(at);
    }
    at += static_cast<uint32_t>(std::strtoul(part.c_str(), nullptr, 16));
  }
  return Readable(at) ? at : 0;
}

std::string Text(uint8_t* base, uint32_t at) {
  std::string text;
  if (!Readable(at & ~3u)) return text;
  for (; text.size() < 300; ++at) {
    const char c = static_cast<char>(REX_LOAD_U8(at));
    if (!c) break;
    text += c == '\n' ? ' ' : c;
  }
  return text;
}

std::atomic<bool> g_print{false};

// The arguments of a printf call of the guest: r4 to r10, then the stack. Doubles take one of them too.
std::string Format(PPCContext& ctx, uint8_t* base, const std::string& format) {
  const uint64_t registers[] = {ctx.r4.u64, ctx.r5.u64, ctx.r6.u64, ctx.r7.u64, ctx.r8.u64, ctx.r9.u64, ctx.r10.u64};
  size_t next = 0;
  std::string out;
  for (size_t i = 0; i < format.size(); ++i) {
    if (format[i] != '%') {
      out += format[i];
      continue;
    }
    const size_t end = format.find_first_of("diuxXcsfgeEGp%", i + 1);
    if (end == std::string::npos) break;
    const char kind = format[end];
    std::string spec = format.substr(i, end - i);
    i = end;
    if (kind == '%') {
      out += '%';
      continue;
    }
    if (spec.find('*') != std::string::npos) return out + "...";
    std::erase_if(spec, [](char c) { return c == 'l' || c == 'h' || c == 'I'; });
    const uint64_t value = next < 7 ? registers[next] : REX_LOAD_U64(ctx.r1.u32 + 80 + 8 * uint32_t(next - 7));
    ++next;
    char text[400];
    if (kind == 's') {
      std::snprintf(text, sizeof(text), (spec + "s").c_str(), Text(base, uint32_t(value)).c_str());
    } else if (std::strchr("fgeEG", kind)) {
      std::snprintf(text, sizeof(text), (spec + kind).c_str(), std::bit_cast<double>(value));
    } else {
      std::snprintf(text, sizeof(text), (spec + (kind == 'p' ? 'X' : kind)).c_str(), uint32_t(value));
    }
    out += text;
  }
  return out;
}

// Commands of this file. Returns false for one that belongs to the engine.
bool Run(PPCContext& ctx, uint8_t* base, uint32_t system, const std::string& text) {
  if (text.empty() || text[0] != '.') return false;
  std::istringstream words(text);
  std::string name;
  words >> name;
  if (name == ".peek") {
    std::string where;
    uint32_t count = 16;
    words >> where >> count;
    const uint32_t at = Resolve(base, where);
    if (!at) {
      std::fprintf(stderr, "peek %s: not readable\n", where.c_str());
      return true;
    }
    for (uint32_t i = 0; i < count; ++i) {
      if (i % 8 == 0) std::fprintf(stderr, "%speek %08X:", i ? "\n" : "", at + 4 * i);
      std::fprintf(stderr, " %08X", REX_LOAD_U32(at + 4 * i));
    }
    std::fprintf(stderr, "\n");
  } else if (name == ".poke") {
    std::string where, value;
    words >> where >> value;
    if (const uint32_t at = Resolve(base, where)) {
      REX_STORE_U32(at, static_cast<uint32_t>(std::strtoul(value.c_str(), nullptr, 16)));
    }
  } else if (name == ".print") {
    std::string value;
    words >> value;
    g_print = value == "on";
  } else if (name == ".starts") {
    // The list of mapStart declarations (sub_826CF110): +1168 entries, +1172 their number.
    constexpr uint32_t kMapStarts = 0x8373461C;
    const uint32_t entries = REX_LOAD_U32(kMapStarts + 1168);
    const uint32_t count = REX_LOAD_U16(kMapStarts + 1172);
    for (uint32_t i = 0; i < count && Readable(entries); ++i) {
      std::fprintf(stderr, "start %s\n", Text(base, REX_LOAD_U32(REX_LOAD_U32(entries + 4 * i) + 4)).c_str());
    }
    std::fprintf(stderr, "starts: %u\n", count);
  } else if (name == ".ents") {
    // As listEntities and teleport (sub_826D1638, sub_826D34F8): the game's virtual function at +456 returns
    // entity i. An entity: +4 name, +12 declaration (its name at +4), +304 physics, whose virtual function
    // at +72 returns the position.
    const uint32_t game = REX_LOAD_U32(0x8364881C);
    const auto call = [&](uint32_t object, uint32_t offset, uint32_t argument) -> uint32_t {
      if (!Readable(object) || !Readable(REX_LOAD_U32(object))) return 0;
      ctx.r3.u64 = object;
      ctx.r4.u64 = argument;
      REX_CALL_INDIRECT_FUNC(REX_LOAD_U32(REX_LOAD_U32(object) + offset));
      return ctx.r3.u32;
    };
    const PPCContext saved = ctx;
    ctx.r1.u32 -= 0x400;
    uint32_t count = 0;
    for (uint32_t i = 0; i < 8192; ++i) {
      const uint32_t entity = call(game, 456, i);
      if (!Readable(entity)) continue;
      const uint32_t position = call(REX_LOAD_U32(entity + 304), 72, 0);
      const uint32_t decl = REX_LOAD_U32(entity + 12);
      if (!Readable(position)) continue;
      std::fprintf(stderr, "entity %s %s %.0f %.0f %.0f\n", Readable(decl) ? Text(base, REX_LOAD_U32(decl + 4)).c_str() : "-",
                   Text(base, REX_LOAD_U32(entity + 4)).c_str(), std::bit_cast<float>(uint32_t(REX_LOAD_U32(position))),
                   std::bit_cast<float>(uint32_t(REX_LOAD_U32(position + 4))), std::bit_cast<float>(uint32_t(REX_LOAD_U32(position + 8))));
      ++count;
    }
    ctx = saved;
    std::fprintf(stderr, "entities: %u\n", count);
  } else if (name == ".where") {
    // The player's entity, as the engine's own teleport finds it: player slot n is entry n + 5 of the game's list at +36.
    const PPCContext saved = ctx;
    ctx.r1.u32 -= 0x400;
    const uint32_t slot = REX_LOAD_U32(0x8373EF88 + 32);
    const uint32_t list = REX_LOAD_U32(REX_LOAD_U32(0x8364881C) + 36);
    ctx.r3.u64 = REX_LOAD_U32(list + 4 * (slot + 5));
    sub_82A06F00(ctx, base);
    const uint32_t physics = Readable(ctx.r3.u32) ? REX_LOAD_U32(ctx.r3.u32 + 304) : 0;
    if (Readable(physics)) {
      ctx.r3.u64 = physics;
      ctx.r4.u64 = 0;
      REX_CALL_INDIRECT_FUNC(REX_LOAD_U32(REX_LOAD_U32(physics) + 72));
      const uint32_t at = ctx.r3.u32;
      std::fprintf(stderr, "player %.0f %.0f %.0f\n", std::bit_cast<float>(uint32_t(REX_LOAD_U32(at))),
                   std::bit_cast<float>(uint32_t(REX_LOAD_U32(at + 4))), std::bit_cast<float>(uint32_t(REX_LOAD_U32(at + 8))));
    }
    ctx = saved;
  } else if (name == ".cmds") {
    // A registered command: +0 next, +4 name, +8 function, +12 argument completion, +16 help.
    for (uint32_t at = REX_LOAD_U32(system + 4); Readable(at); at = REX_LOAD_U32(at)) {
      std::fprintf(stderr, "command %08X %s: %s\n", uint32_t(REX_LOAD_U32(at + 8)), Text(base, REX_LOAD_U32(at + 4)).c_str(),
                   Text(base, REX_LOAD_U32(at + 16)).c_str());
    }
  }
  return true;
}
}  // namespace

void RunEngineCommand(const std::string& text) {
  std::lock_guard lock(g_lock);
  g_commands.push_back(text);
}

// idCmdSystemLocal::ExecuteCommandBuffer, called by the main loop.
REX_EXTERN(__imp__sub_8261DA28);
REX_HOOK_RAW(sub_8261DA28) {
  std::vector<std::string> commands;
  {
    std::lock_guard lock(g_lock);
    commands.swap(g_commands);
  }
  const uint32_t system = ctx.r3.u32;
  for (const std::string& command : commands) {
    if (Run(ctx, base, system, command)) continue;
    const PPCContext saved = ctx;
    const uint32_t text = (ctx.r1.u32 - 0x1000) & ~15u;
    for (size_t i = 0; i < command.size() && i < 1000; ++i) REX_STORE_U8(text + uint32_t(i), command[i]);
    const uint32_t end = text + uint32_t(std::min<size_t>(command.size(), 1000));
    REX_STORE_U8(end, '\n');
    REX_STORE_U8(end + 1, 0);
    ctx.r1.u32 = text - 0x200;
    ctx.r4.u64 = text;
    sub_8261DA18(ctx, base);
    ctx = saved;
    std::fprintf(stderr, "cmd: %s\n", command.c_str());
  }
  __imp__sub_8261DA28(ctx, base);
}

// Every print of the engine, an empty function in the shipped game. The same function stands for other
// empty methods, so only a first argument that is text in the executable's constants is a print.
REX_EXTERN(__imp__sub_82601FD0);
REX_HOOK_RAW(sub_82601FD0) {
  if (!g_print) return;
  const uint32_t format = ctx.r3.u32;
  if (format < 0x82000000 || format >= 0x823B0000) return;
  const std::string text = Text(base, format);
  if (text.find_first_of(" %") == std::string::npos || !std::all_of(text.begin(), text.end(), [](char c) { return c == '\t' || (c >= ' ' && c <= '~'); })) return;
  std::fprintf(stderr, "engine: %s\n", Format(ctx, base, text).c_str());
}
