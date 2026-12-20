#!/usr/bin/env python3
"""Complete the generated C++ after every `rexglue codegen`.

ReXGlue 0.13.1 does not translate ldbrx and stdbrx (load and store a doubleword with its bytes
reversed) and writes a call that ends the game in their place. The Evil Within uses both in
sub_824DF6B0, the block writer of its virtual texture transcoder. This script writes them out.

It also puts four memory barriers into the engine's job queue. sub_82634240 writes a job list into a
slot and then raises the write counter; the worker threads in sub_826338E0 read that counter, take the
slot and then raise the read counter. All of these are plain loads and stores, which the console's
in-order processor kept in order. Apple's processors may reorder them, and a worker then took an empty
slot and crashed on a read from address 8.

It may run more than once, and it fails when it meets any other instruction that was left out, or when
the code of the job queue is not what it expects.
"""

from pathlib import Path
import re
import sys

PROJECT = Path(__file__).resolve().parent
LINE = re.compile(
    r"\t// (ldbrx|stdbrx) r(\d+),(0|r\d+),r(\d+)\n"
    r"\t// UNIMPLEMENTED: \1\n"
    r"\tREX_UNIMPLEMENTED\(0x[0-9A-F]{8}, \"\1\"\);\n"
)

BEFORE, AFTER = "before", "after"
# function, instruction, its line of C++, where the barrier goes, which barrier
BARRIERS = (
    ("826338E0", "lwz r10,328(r21)", "ctx.r10.u64 = REX_LOAD_U32(ctx.r21.u32 + 328);", AFTER, "acquire"),
    ("826338E0", "stw r11,324(r21)", "REX_STORE_U32(ctx.r21.u32 + 324, ctx.r11.u32);", BEFORE, "release"),
    ("82634240", "lwz r10,-4(r30)", "ctx.r10.u64 = REX_LOAD_U32(ctx.r30.u32 + -4);", AFTER, "acquire"),
    ("82634240", "stw r11,328(r31)", "REX_STORE_U32(ctx.r31.u32 + 328, ctx.r11.u32);", BEFORE, "release"),
)


def add_barriers(texts: dict) -> int:
    """Puts the missing barriers into the job queue; returns how many were added now."""
    added = 0
    for function, instruction, code, place, kind in BARRIERS:
        start = f"DEFINE_REX_FUNC(sub_{function}) {{"
        names = [name for name, text in texts.items() if start in text]
        if len(names) != 1:
            raise ValueError(f"sub_{function} is not there exactly once")
        text = texts[names[0]]
        begin = text.index(start)
        end = text.index("\n}\n", begin)
        body = text[begin:end]
        line = f"\t// {instruction}\n\t{code}\n"
        fence = f"\tstd::atomic_thread_fence(std::memory_order_{kind});  // job queue\n"
        if body.count(line) != 1:
            raise ValueError(f"sub_{function}: '{instruction}' is not there exactly once")
        fixed = line + fence if place == AFTER else fence + line
        if fixed in body:
            continue
        texts[names[0]] = text[:begin] + body.replace(line, fixed) + text[end:]
        added += 1
    return added


def translate(match: re.Match) -> str:
    name, value, first, second = match.groups()
    address = f"ctx.r{second}.u32"
    if first != "0":
        address = f"ctx.{first}.u32 + {address}"
    register = f"ctx.r{value}.u64"
    line = f"\t// {name} r{value},{first},r{second}\n\tea = {address};\n"
    if name == "ldbrx":
        return line + f"\t{register} = __builtin_bswap64(REX_LOAD_U64(ea));\n"
    return line + f"\tREX_STORE_U64(ea, __builtin_bswap64({register}));\n"


def main() -> int:
    folder = Path(sys.argv[1]) if len(sys.argv) > 1 else PROJECT / "local/generated/default"
    texts = {path: path.read_text(encoding="utf-8") for path in sorted(folder.glob("*_recomp.*.cpp"))}
    before = dict(texts)
    changed = 0
    for path, text in texts.items():
        if "REX_UNIMPLEMENTED(" not in text:
            continue
        texts[path], count = LINE.subn(translate, text)
        if "REX_UNIMPLEMENTED(" in texts[path]:
            print(f"{path.name}: an instruction this script does not know was left out", file=sys.stderr)
            return 1
        changed += count
    try:
        barriers = add_barriers(texts)
    except ValueError as error:
        print(f"The job queue has changed: {error}", file=sys.stderr)
        return 1
    for path, text in texts.items():
        if text != before[path]:
            path.write_text(text, encoding="utf-8")
    print(f"{changed} byte-reversed doubleword loads and stores written out, {barriers} barriers added")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
