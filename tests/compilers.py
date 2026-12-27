#!/usr/bin/env python3
"""The published Cairo compilers against this library.

  hints     every hint that a compiler knows has a line in include/hint.def
            with the same arguments, no line is made up, and the loaders know
            every form of an operand
  classes   the files of tests/classes come from the sources beside them
  reader    this script stops at source text that it cannot read. `make check`
            runs this one. The others need a network

Each download is a public release with its SHA-256 here. `hints --newest`
adds the newest version of the compiler, which a scheduled job uses to find a
new hint before a contract has it."""
import argparse
from hashlib import sha256
import io
import json
from pathlib import Path
import re
import subprocess
import sys
import tarfile
from tempfile import TemporaryDirectory
from urllib.request import Request, urlopen

ROOT = Path(__file__).resolve().parents[1]
CLASSES = ROOT/'tests/classes'

# cairo-lang-casm on crates.io: each version that added, changed or dropped a
# hint, with a few between.
CRATES = {
    '0.1.0': 'd62c2624c7f3960f35db48c4c40a29adc92bb257616b1be19d84d8f9409cbe88',
    '1.0.0-alpha.2': '49747ab8b151968c87803ec6d318b6470f393f914f48a4e052898099dc3f454a',
    '1.0.0-alpha.3': 'f22077435f5b4a97f51e696dc710444986ca3f7ca1a91a4784d367694bee21d9',
    '1.0.0-alpha.6': '581e6d726310ccd970eb0d445dd21cdea2ebc33d8093ed5d52dbbfcc66abb66e',
    '1.0.0-alpha.7': '8cdddd767a1c0f3bfc6bcb88fc6a598d6af51c6ece8536ec8ae53ccbbef68441',
    '1.0.0-rc0': '4f63e9b805096399da49f835701af02ee9d93ce524c418439e16ca2d6dd0ec59',
    '1.1.0-alpha0': '4dba9ce4e6940ef254288d052c6e6f243ba98420e8be0966dd3d196a776ff7d2',
    '1.1.1': '076a07a68b7f4b3f04e0e23f1e4bee42358abab54929b7842b42108bdb76a164',
    '2.0.0-rc4': '39238f3b4940f83ac16ab17300635fe326ba8f371245ac1041905a989c884c5e',
    '2.0.2': '65519f6686244c4ba6be09c6ef3d8146d1d4d5c87cbb6693671117c0ae2a5b01',
    '2.1.0': '4c2be5e37ae499d027c5b5ad0c468f722c249bdc849c9eff9b22e8c40c5d7ef8',
    '2.4.0': '2850dc1d46d5bfb64c5ed0bc7ccd4821e4d4c36a8f2678a897df7c2bfaefe6fc',
    '2.7.0': '4a43421bf72645b3a562d264747166d6f093e960a69dfa38b67bb3209e370366',
    '2.9.0': '7635bcfdc89a7b88ee1b906d1c5320a2da796fcfaa22a47fd8d8f778dbec8847',
    '2.10.1': 'e3670c7c84c310dfc96667b6f10c37e275ed750761058e8052cace1d1853a03b',
    '2.11.4': '34f666086bfda27b0b1c708d4c9aca097508870381ddfcc1c97f442b2430d079',
    '2.15.0': '84e6207b0fd16c0d188e91c81ad4e96bbc6c3cd92e128c832d9fbc87e0a4a11e',
    '2.19.6': '6a1076d396740683f58731fa52a6e64bf2cfaa0499bc4501928ff1ea6f9047eb',
    '2.22.0': '81a6d3ea3da13f3453a24203885be2ab0528ef3e7feac293b0dd53f07792c586',
}
# The compiler on GitHub, for Linux on x86-64.
RELEASES = {
    '1.0.0-alpha.6': '2f98115c27093f3f8eaeaac08b6747ed07287aee11f9f57a8badd8faac0ccbd6',
    '1.0.0-alpha.7': '19e862c6fe026c59f63201dcf88bf7a7a01efeb7dc0323afd6d031822e01f9df',
    '1.0.0-rc0': '7654127028941143dc092b461c3396f7a5944737ab2ec548c4fed2dd7154b8b1',
    '2.0.2': 'ade21d312ddac5076cf4496095bca25a1f63eab1914219a2f532805910bc6570',
    '2.6.3': '36218e8ddeda0893c0a4fa5d1870d9b18a7959e7416da29a90e0192dc86c00ec',
    '2.11.4': '4eef4c566c7a798f760e1ecca7e52a144aee0e80d3b82159851d29b9c77d0cba',
    '2.15.0': '1f49ace7c20d229e304243aed5e9bb2c743a2da9c056cae005215d11192aaea7',
    '2.22.0': 'd428189bdfb526a45636de92134b43cb685847ecdb7e6ad5f1321138ed36f86c',
}


def fetch(url, digest=None):
    with urlopen(Request(url, headers={'User-Agent': 'cairo-vm-c'}), timeout=120) as answer:
        data = answer.read()
    if digest and sha256(data).hexdigest() != digest:
        sys.exit(f'{url}: not the file with the SHA-256 {digest}')
    return data


def newest():
    """Release candidates too: they show what comes. The index has the SHA-256."""
    rows = [json.loads(line) for line in
            fetch('https://index.crates.io/ca/ir/cairo-lang-casm').splitlines()]

    def order(row):
        number, _, candidate = row['vers'].partition('-')
        return ([int(n) for n in number.split('.')], not candidate,
                [int(n) for n in re.findall(r'\d+', candidate)])
    row = max((row for row in rows if not row['yanked']), key=order)
    return row['vers'], row['cksum']


# The types of an operand. tools/casm.py and bindings/rust/src/casm.rs read
# these forms, and tests/casm.json has an example of each.
OPERANDS = {
    'ResOperand': 'Deref(CellRef), DoubleDeref(CellRef, i16), Immediate(BigIntAsHex), BinOp(BinOpOperand)',
    'BinOpOperand': 'pub op: Operation, pub a: CellRef, pub b: DerefOrImmediate',
    'DerefOrImmediate': 'Deref(CellRef), Immediate(BigIntAsHex)',
    'Operation': 'Add, Mul',
    'CellRef': 'pub register: Register, pub offset: i16',
    'Register': 'AP, FP',
}


def body(source, name):
    """What stands between the braces of a type, without comments and attributes."""
    source = re.sub(r'//[^\n]*|/\*.*?\*/', '', source, flags=re.S)
    deep = r'[^\[\]]'
    for _ in range(3):
        deep = rf'(?:[^\[\]]|\[{deep}*\])'
    source = re.sub(rf'#\[{deep}*\]', '', source)
    found = re.findall(rf'\b(?:enum|struct)\s+{name}\s*\{{((?:[^{{}}]|\{{[^{{}}]*\}})*)\}}', source)
    if len(found) != 1:
        raise ValueError(f'cannot find the type {name}')
    return ' '.join(found[0].split()).removesuffix(',').strip()


def enums(source):
    """List (name, inputs, outputs) for each hint that `enum Hint`, the type in
    a CASM file, can hold. ValueError if any of it has an unknown form."""
    hints, types = [], ['Hint']
    for kind in types:                          # grows below
        rest = body(source, kind)
        while rest:
            variant = re.match(r'(\w+) ?(?:\{([^{}]*)\}|\((\w+)\))? ?(?:, ?|$)', rest)
            if not variant:
                raise ValueError(f'cannot read {kind} from "{rest[:60]}" on')
            rest = rest[variant.end():]
            name, fields, inner = variant.groups()
            if inner:                           # wraps another enum
                types.append(inner)
                continue
            arguments = {False: set(), True: set()}
            for field in filter(None, (x.strip() for x in (fields or '').split(','))):
                match = re.fullmatch(r'(\w+): (\w+)', field)
                if not match:
                    raise ValueError(f'cannot read the field "{field}" of {name}')
                key, of = match.groups()
                # Any other type is no operand, so no line of the table fits.
                known = of in ('CellRef', 'ResOperand', 'DerefOrImmediate')
                arguments[of == 'CellRef'].add(key if known else field)
            hints.append((name, arguments[False], arguments[True]))
    return hints


def operands(source):
    """Yield what is new in the types of an operand."""
    for name, known in OPERANDS.items():
        text = re.sub(r'\bBigInt\b', 'BigIntAsHex', body(source, name))
        if text != known:
            yield f'{name} is now {{ {text} }}. Teach both loaders and add it to tests/casm.json'


def problems(compilers, table):
    """compilers: {version: [(name, inputs, outputs)]}. table: casm.HINTS."""
    used = set()
    for version, hints in compilers.items():
        for name, inputs, outputs in hints:
            if name not in table:
                yield f'{version}: {name} has no line'
                continue
            for i, row in enumerate(table[name]):
                # A refused line behind another is an old form, never a newer one.
                old = row.refused and (name, i-1) not in used
                if old or (set(row.inputs), set(row.outputs)) == (inputs, outputs):
                    used.add((name, i))
                    break
            else:
                yield (f'{version}: {name} has the inputs {" ".join(sorted(inputs)) or "(none)"} '
                       f'and the outputs {" ".join(sorted(outputs)) or "(none)"}')
    for name, rows in table.items():
        for i, row in enumerate(rows):
            if (name, i) not in used:
                yield f'{name} ({row.kind}): no compiler has this hint'


def compare_hints(args):
    sys.path.insert(0, str(ROOT/'tools'))
    import casm
    crates = dict(CRATES)
    if args.newest:
        version, digest = newest()
        print(f'the newest compiler is {version}')
        crates[version] = digest
    compilers, found = {}, []
    for version, digest in crates.items():
        name = f'cairo-lang-casm-{version}'
        data = fetch(f'https://static.crates.io/crates/cairo-lang-casm/{name}.crate', digest)
        with tarfile.open(fileobj=io.BytesIO(data)) as crate:
            files = [f'{name}/src/hints/mod.rs', f'{name}/src/hints.rs']
            path = next(path for path in files if path in crate.getnames())
            read = lambda path: crate.extractfile(path).read().decode()
            try:
                compilers[version] = enums(read(path))
                found += [f'{version}: {new}' for new in operands(read(f'{name}/src/operand.rs'))]
            except ValueError as error:
                found.append(f'{version}: {error}')
    found += problems(compilers, casm.HINTS)
    if found:
        sys.exit('\n'.join([*found, 'docs/hints.md says how to add a hint.']))
    rows = [row for rows in casm.HINTS.values() for row in rows]
    print(f'{len(crates)} compilers from {min(crates)} on: each hint has its line and its arguments. '
          f'{sum(not row.refused for row in rows)} run, {sum(bool(row.refused) for row in rows)} refused')


SOURCE = """
// enum Hint { Commented }
#[derive(Eq)] pub enum Hint {
    #[cfg_attr(feature = "x", codec(index = 0))]
    Core(CoreHint),
    Tests(TestHint),
}
impl From<CoreHint> for Hint { }
pub enum CoreHint {
    /// Compares { lhs, rhs }.
    Less { lhs: ResOperand, rhs: DerefOrImmediate, /* of [ap] */ dst: CellRef },
    #[x(y[z[0]])] Nothing,
}
pub enum TestHint { Cheat { selector: BigIntAsHex, }, }
"""


def check_reader(args):
    less = ('Less', {'lhs', 'rhs'}, {'dst'})
    assert enums(SOURCE) == [less, ('Nothing', set(), set()), ('Cheat', {'selector: BigIntAsHex'}, set())]
    # What a new compiler could write. A hint must not get lost in any of them.
    for old, new, text in (
            ('enum CoreHint {', 'enum CoreHint<T> {', 'cannot find the type CoreHint'),
            ('Tests(TestHint)', 'Tests(TestHint), Other(OtherHint)', 'cannot find the type OtherHint'),
            ('Tests(TestHint)', 'Tests(Box<TestHint>)', 'cannot read Hint from "Tests(Box'),
            ('Tests(TestHint)', 'Tests(TestHint, u8)', 'cannot read Hint from "Tests('),
            ('Nothing,', 'Nothing = 3,', 'cannot read CoreHint from "Nothing = 3'),
            ('Nothing,', 'Nothing { a: Option<ResOperand> },', 'cannot read the field "a: Option<'),
            ('Nothing,', 'Nothing { a: [CellRef; 2] },', 'cannot read the field "a: ['),
            ('Nothing,', 'Nothing { a: Args { b: CellRef } },', 'cannot find the type CoreHint'),
            ('pub enum Hint', 'pub type Hint = Vec<CoreHint>; enum Old', 'cannot find the type Hint')):
        assert old in SOURCE
        try:
            hints = enums(SOURCE.replace(old, new))
        except ValueError as error:
            assert text in str(error), error
        else:
            raise AssertionError(f'{new} was read as {hints}')
    types = ''.join(f'pub struct {name} {{ {text}, }}\n' for name, text in OPERANDS.items())
    assert not list(operands(types))
    for old, new in (('Add, Mul', 'Add, Mul, Sub'), ('BinOp(', 'Triple(CellRef), BinOp('), ('i16', 'i32')):
        assert len(list(operands(types.replace(old, new)))) >= 1, new
    print('compilers: stops at source text that it cannot read')


def compile_class(version, folder):
    data = fetch('https://github.com/starkware-libs/cairo/releases/download/'
                 f'v{version}/release-x86_64-unknown-linux-musl.tar.gz', RELEASES[version])
    with tarfile.open(fileobj=io.BytesIO(data)) as release:
        release.extractall(folder, filter='data')
    old = version.startswith('1.')
    allowed = ['--allowed-libfuncs-list-name', 'testnet_v0.1.0' if old else 'all']
    compiler, second = (Path(folder)/'cairo/bin'/name
                        for name in ('starknet-compile', 'starknet-sierra-compile'))
    options = subprocess.run([compiler, '--help'], check=True, text=True, capture_output=True).stdout
    single = ['--single-file'] * ('--single-file' in options)
    sierra = Path(folder)/'class.json'
    subprocess.run([compiler, *single, *allowed, CLASSES/f'keys_v{0 if old else 2}.cairo', sierra],
                   check=True)
    casm = subprocess.run([second, *allowed, sierra], check=True, text=True, capture_output=True).stdout
    return json.dumps(json.loads(casm), separators=(',', ':')) + '\n'


def compile_classes(args):
    wrong = []
    stored = {path.name for path in CLASSES.glob('*.casm.json')}
    if stored != {f'{version}.casm.json' for version in RELEASES} and not args.write:
        sys.exit('tests/classes has other files than RELEASES names')
    for version in RELEASES:
        path = CLASSES/f'{version}.casm.json'
        with TemporaryDirectory() as folder:
            text = compile_class(version, folder)
        if args.write:
            path.write_text(text)
        elif path.read_text() != text:
            wrong.append(f'{path.name}: Cairo {version} compiles the source to another class')
    if wrong:
        sys.exit('\n'.join(wrong))
    print(f'{len(RELEASES)} compilers: {", ".join(RELEASES)}. All classes are as stored')


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(required=True)
    hints = commands.add_parser('hints')
    hints.add_argument('--newest', action='store_true')
    hints.set_defaults(run=compare_hints)
    classes = commands.add_parser('classes')
    classes.add_argument('--write', action='store_true', help='store what the compilers give')
    classes.set_defaults(run=compile_classes)
    commands.add_parser('reader').set_defaults(run=check_reader)
    args = parser.parse_args()
    args.run(args)


if __name__ == '__main__':
    main()
