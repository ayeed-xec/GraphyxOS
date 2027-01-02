# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

"""The cases of the image "programs" (Tests/images/programs/init.c): what each of the programs is
given and what it has to write.

    cases.py <new directory> <Homebrew's prefix>

No expected output is a copy of what a program wrote in our system. Each follows from the input
here, from Python's own zlib and bz2, or from the format strings in the program's source: pngfix.c
of libpng, dumpfile.cc of LevelDB, xmlfile.c of Expat, jv_aux.c of jq, luaconf.h and lobject.c of
Lua, bzip2.c.
"""

import bz2
import os
import struct
import sys
import zlib

OUT = sys.argv[1]
os.mkdir(OUT)
H = sys.argv[2] + '/opt/'


def case(n, run, inp=None, out=b'', status=None):
    w = lambda s, b: open(os.path.join(OUT, n + '.' + s), 'xb').write(
        b if isinstance(b, bytes) else b.encode()
    )
    w('run', ''.join(a + '\n' for a in run))
    if inp is not None:
        w('in', inp)
    if out:
        w('out', out)
    if status:
        w('status', f'{status}\n')


case(
    'lua-version',
    [H + 'lua/bin/lua', '-e', 'print(_VERSION, 6 * 7, 7 // 2, 7 / 2, math.type(1 << 40), 1 << 40)'],
    None,
    'Lua 5.5\t42\t3\t3.5\tinteger\t1099511627776\n',
)
lua = '''-- strings, patterns and number formats: libc's printf, strtod and ctype
print(("%5d|%-5s|%05.1f|%x|%q"):format(42, "ab", 3.14159, 255, "a\\nb"))
print(tostring(0.1), 1e100, -0.0, 1 / 0, 2 ^ 53, math.pi)
print(("one two  three"):gsub("%s+", "-"))
print(tonumber("0x1p4"), tonumber("1e2"), tonumber("08"), tonumber("z", 36), tonumber("x"))
-- tables, closures and sorting
local t = {5, 3, 9, 1, 7}
table.sort(t, function(a, b) return a > b end)
print(table.concat(t, ","), #t, select("#", table.unpack(t)))
-- coroutines
local co = coroutine.wrap(function(a) local b = coroutine.yield(a + 1) return b * 2 end)
print(co(1), co(10))
-- errors unwind with longjmp
print(pcall(error, {code = 1}) == false, select(2, pcall(error, "plain", 0)))
print(select(2, pcall(function() local x = nil; return x.y end)):match("index a nil value") ~= nil)
-- the heap
local s = {}
for i = 1, 200000 do s[i] = tostring(i) end
print(#table.concat(s), collectgarbage("count") > 1000)
local before = collectgarbage("count")
s = nil
collectgarbage()
print(collectgarbage("count") < before / 4)
-- binary data, files, time and the environment
print(string.unpack("<i4", string.pack("<i4", -2)))
print(os.date("!%Y-%m-%d %H:%M:%S", 86400), os.time({year = 2001, month = 9, day = 9, hour = 1, min = 46, sec = 40}) ~= nil)
print(os.getenv("HOME"), os.getenv("NONE"))
local f, message, code = io.open("/no/such/file")
print(f, message, code)
for line in io.lines("/cases/lua-script.status") do print(line) end
io.stderr:write("to stderr\\n")
os.exit(3)
'''
n = sum(len(str(i)) for i in range(1, 200001))
out = '''   42|ab   |003.1|ff|"a\\
b"
0.1\t1e+100\t-0.0\tinf\t9.007199254741e+15\t3.1415926535898
one-two-three\t2
16.0\t100.0\t8\t35\tnil
9,7,5,3,1\t5\t5
2\t20
true\tplain
true
%d\ttrue
true
-2\t5
1970-01-02 00:00:00\ttrue
/\tnil
nil\t/no/such/file: No such file or directory\t2
3
to stderr
''' % n
# Lua 5.5 prints a float with the digits it needs to be read back.
out = out.replace('9.007199254741e+15', '9007199254740992.0').replace(
    '3.1415926535898', '3.1415926535897931'
)
case('lua-script', [H + 'lua/bin/lua', '-'], lua, out, 3)
case(
    'expat-well-formed',
    [H + 'expat/bin/xmlwf'],
    '<?xml version="1.0" encoding="UTF-8"?>\n<!DOCTYPE a [<!ENTITY e "x">]>\n<a b="1">&e;<c/>\u00e9</a>\n',
)
case(
    'expat-mismatch',
    [H + 'expat/bin/xmlwf'],
    '<a>\n  <b></c>\n</a>\n',
    'STDIN:2:7: mismatched tag\n',
    2,
)


def chunk(t, d):
    return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))


# 240 bytes and the window of 256 they need, so that pngfix has nothing to change: "OK", 8 bits
raw = b''.join(b'\0' + bytes((x * y) & 255 for x in range(15)) for y in range(15))
co = zlib.compressobj(9, zlib.DEFLATED, 9)
z = co.compress(raw) + co.flush()
flg = 0xC0
flg += 31 - ((0x08 << 8 | flg) % 31)
z = bytes([8, flg]) + z[2:]
assert zlib.decompress(z, 8) == raw
png = (
    b'\x89PNG\r\n\x1a\n'
    + chunk(b'IHDR', struct.pack('>IIBBBBB', 15, 15, 8, 0, 0, 0, 0))
    + chunk(b'IDAT', z)
    + chunk(b'IEND', b'')
)
open(os.path.join(OUT, 'libpng-good.png'), 'xb').write(png)
case(
    'libpng-good',
    [H + 'libpng/bin/pngfix', '/cases/libpng-good.png'],
    None,
    f'IDAT OK  maximum 8 8 {len(z)} 240 /cases/libpng-good.png\n',
)
case(
    'leveldb-log',
    [H + 'leveldb/bin/leveldbutil', 'dump', '/cases/000003.log'],
    None,
    "--- offset 0; sequence 1\n  put 'name' 'value'\n  del 'gone'\n",
)


def crc32c(b):
    c = 0xFFFFFFFF
    for x in b:
        c ^= x
        for _ in range(8):
            c = (c >> 1) ^ (0x82F63B78 if c & 1 else 0)
    return c ^ 0xFFFFFFFF


batch = struct.pack('<QI', 1, 2) + b'\1\4name\5value' + b'\0\4gone'
c = crc32c(b'\1' + batch)
c = (((c >> 15) | (c << 17)) + 0xA282EAD8) & 0xFFFFFFFF
open(os.path.join(OUT, '000003.log'), 'xb').write(struct.pack('<IHB', c, len(batch), 1) + batch)
text = ''.join(
    f'{i:05d} the quick brown fox jumps over the lazy dog\n' for i in range(4000)
).encode()
case(
    'bzip2-compress',
    [H + 'bzip2/bin/bzip2', '-9', '-c'],
    text[:60000],
    bz2.compress(text[:60000], 9),
)
case(
    'bzip2-decompress', [H + 'bzip2/bin/bzip2', '-dc'], bz2.compress(text[:60000], 9), text[:60000]
)
case(
    'bzip2-damaged',
    [H + 'bzip2/bin/bzip2', '-tv'],
    b'not a bzip2 file',
    '  (stdin): bad magic number (file not created by bzip2)\n\nYou can use the `bzip2recover\' program to attempt to recover\ndata from undamaged sections of corrupted files.\n\n',
    2,
)
md = '# Title\n\nSome *emphasis*, `code` and a [link](http://example.org/ "t").\n\n1. one\n2. two\n\n> quote & "more"\n\n```c\nint a < b;\n```\n'
html = '<h1>Title</h1>\n<p>Some <em>emphasis</em>, <code>code</code> and a <a href="http://example.org/" title="t">link</a>.</p>\n<ol>\n<li>one</li>\n<li>two</li>\n</ol>\n<blockquote>\n<p>quote &amp; &quot;more&quot;</p>\n</blockquote>\n<pre><code class="language-c">int a &lt; b;\n</code></pre>\n'
case('cmark-html', [H + 'cmark/bin/cmark'], md, html)
js = '{"b":[3,1,2],"a":{"x":1.5,"y":null},"s":"h\u00e9llo w\u00f6rld"}'
case(
    'jq-filter',
    [
        H + 'jq/bin/jq',
        '-c',
        '-S',
        '{sum: (.b | add), sorted: (.b | sort), keys: keys, up: (.s | ascii_upcase), n: (.s | length), m: (.s | test("w.rld$")), a}',
    ],
    js,
    '{"a":{"x":1.5,"y":null},"keys":["a","b","s"],"m":true,"n":11,"sorted":[1,2,3],"sum":6,"up":"H\u00e9LLO W\u00f6RLD"}\n',
)
case(
    'jq-error',
    [H + 'jq/bin/jq', '.a.b'],
    '{"a":1}',
    'jq: error (at <stdin>:0): Cannot index number with string ("b")\n',
    5,
)
