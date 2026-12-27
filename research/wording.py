"""What new C code may not say.

The judge measures one build and tests others. Code that can tell which one it is in could
be right where it is tested and fast where it is counted. A list of forbidden names is
never complete, so this works the other way round: a name that the compiler or a header
gives has to be in src/ or include/ of the base, or in the few patterns below. Whoever
needs another one adds it here in a pull request of its own.
"""
import re
import shutil
import subprocess

RESERVED = re.compile(r"_\w*|\w*__")                # the compiler and its headers own these
FINE = re.compile(r"_mm\d*_\w+|__m\d+i?|__mmask\d+|__builtin_(expect|unreachable|prefetch|assume_aligned|convertvector|"
                  r"shufflevector|shuffle|mem(cpy|set|cmp|move)|(ctz|clz|popcount|ffs|parity)l{0,2}|bswap(16|32|64)|"
                  r"(add|sub|mul|[us](add|sub|mul)l{0,2})_overflow|(add|sub)cl{0,2})")
ATTRIBUTES = {"unused", "noinline", "always_inline", "vector_size", "aligned", "may_alias", "const", "pure", "hot", "cold",
              "nonnull", "warn_unused_result", "fallthrough"}
HEADERS = {"limits.h", "stddef.h", "stdlib.h", "string.h", "immintrin.h", "arm_neon.h"}
NAME = re.compile(r"\b[A-Za-z_]\w*")
QUIET = re.compile(r"/\*.*?\*/|\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])*'", re.S)
LINE = re.compile(r"^\s*#\s*(\w+)(.*)$", re.M)


def spliced(text):
    """Lines that a backslash joins are one line for the compiler."""
    return re.sub(r"\\[ \t]*\r?\n", "", text)


def plain(text):
    """Without comments and the content of strings."""
    return QUIET.sub(lambda m: " " if m[0][0] == "/" else m[0][0] * 2, spliced(text))


def asked(text):
    """The names in #if and its like."""
    return {n for how, rest in LINE.findall(text) if how in ("if", "ifdef", "ifndef", "elif") for n in NAME.findall(rest)}


def defined(text):
    return {m[1] for how, rest in LINE.findall(text) if how == "define" and (m := re.match(r"\s*(\w+)", rest))}


def attributes(text):
    """The names in each __attribute__((...)), or what stands there instead."""
    for m in re.finditer(r"__attribute__\s*", text):
        depth, at = 0, m.end()
        if not text.startswith("((", at):
            yield text[at:at+20].split("\n")[0]
            continue
        for word in re.finditer(r"\w+|[()]", text[at:]):
            depth += {"(": 1, ")": -1}.get(word[0], 0)
            if not depth:
                break
            if depth == 2 and word[0] not in "()":
                yield word[0]


def system_header(name):
    """Does the compiler have a header of this name itself?"""
    cc = next(filter(None, map(shutil.which, ("cc", "gcc", "clang"))), None)
    if not cc:
        raise SystemExit("no C compiler here, so the names of new headers cannot be checked")
    return not subprocess.run([cc, "-E", "-xc", "-", "-o", "/dev/null"], input=f"#include <{name}>\n", text=True,
                              capture_output=True).returncode


def problems(base, now, changed):
    """base and now: {path: text} of all files of the base, and of src/ and include/ with the
    change. changed: the paths of the new and the edited files in src/."""
    code = {p: plain(t) for p, t in base.items() if p.startswith(("src/", "include/"))}
    others = {p: t for p, t in base.items() if p not in code}
    new = {p: plain(t) for p, t in now.items()}
    known = {n for t in code.values() for n in NAME.findall(t) if RESERVED.fullmatch(n)}
    conditions = {n for t in code.values() for n in asked(t)}
    makes = "\n".join(t for p, t in others.items() if p.endswith(("Makefile", ".py", ".yml", ".c", ".h")))
    given = set(re.findall(r"-D\s*(\w+)", makes))   # by the flags of some build
    outside = given | {n for p, t in others.items() if p.endswith((".c", ".h")) for n in defined(spliced(t))}
    own = {n for t in new.values() for n in defined(t)} - outside
    headers = {m for t in base.values() for m in re.findall(r"#\s*include\s*[<\"](?:.*/)?([\w.]+)[>\"]", t)}
    bad = []
    for path in changed:
        text = new[path]
        names = {n for n in NAME.findall(text) if RESERVED.fullmatch(n) and n not in known and not FINE.fullmatch(n)}
        bad += [f"{path}: {n} can tell the code who looks at it" for n in sorted(names)]
        bad += [f"{path}: #if asks for {n}, which the build does not say" for n in
                sorted(asked(text) - conditions - own - names - {"defined"})]
        bad += [f"{path}: __attribute__(({n})) is not one of those in use" for n in attributes(text) if n not in ATTRIBUTES]
        bad += [f"{path}: '{w}' has no place in an exact computation" for w in ("float", "double") if w in NAME.findall(text)]
        if re.search(r"\?\?[=/'()!<>-]|%:", text):
            bad.append(f"{path}: write out trigraphs and digraphs")
        for how, rest in LINE.findall(QUIET.sub(lambda m: " " if m[0][0] == "/" else m[0], spliced(now[path]))):
            name = re.fullmatch(r"\s*(?:\"(\w+\.(?:h|def))\"|<(\w+\.h)>)\s*", rest)
            if how == "include" and not (name and (name[2] in HEADERS or {f"src/{name[1]}", f"include/{name[1]}"} & set(now))):
                bad.append(f"{path}: #include {rest.strip()}: only the headers of src/ and include/ and {', '.join(sorted(HEADERS))}")
            elif how in ("pragma", "line", "include_next", "import"):
                bad.append(f"{path}: #{how} is not in use here")
        file = path.split("/")[-1]
        if path not in base and file.endswith(".h") and (file in headers or system_header(file)):
            bad.append(f"{path}: another header has this name, and tests that look for it would find this one")
    for n in sorted(given & conditions):
        # Builds of the tests set these. The public benchmark sets CVM_USE_INT128 alone.
        count = [sum(len(re.findall(rf"\b{n}\b", t)) for t in files.values()) for files in (code, new)]
        if count[1] > count[0] and n != "CVM_USE_INT128":
            bad.append(f"{n}: only tests and proofs set it, so it may not choose more than it does")
    return bad


# ---- Proofs of a contributor ---------------------------------------------------------

# Lean runs programs while it checks a file. With only these imports and without these
# words a file can state and prove, and not write files, change the language or go around
# the kernel. research/replay.lean then checks the result with the kernel alone.
IMPORTS = re.compile(r"(Init|Std|formal\.spec)(\.\w+)*")
PROGRAM = re.compile(r"#(?!\[)\w+|\b(run_\w+|elab\w*|macro\w*|syntax|declare_syntax_cat|initialize|builtin_\w+|unsafe\w*|"
                     r"implemented_by|extern|export|csimp|IO|Lean|debug|simproc\w*|dbg_trace)\b")


def proof_problems(path, text):
    """Why this file may not be given to Lean, if anything. Comments count too, because to
    find them needs a parser."""
    bad = [f"{path}: it imports {m}. Use Init, Std and formal.spec" for m in re.findall(r"\bimport\s+(?:all\s+)?(\S+)", text)
           if not IMPORTS.fullmatch(m)]
    if found := PROGRAM.search(text):
        bad.append(f"{path}: '{found[0]}' runs or changes a program. A file here only states and proves")
    return bad
