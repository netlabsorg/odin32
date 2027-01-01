#!/usr/bin/env python3
# widl 8.5 describes "[out] LPOLESTR *" (typedef [string]) by the inner pointer. The proxies then return the string in the
# wrong place. The entry for the outer pointer (FC_RP [pointer_deref]) stands right before it: use that one.
import re, sys
for f in sys.argv[1:]:
    s = open(f).read()
    ent = {int(m[1]): (int(m[2], 16), int(m[3], 16)) for m in re.finditer(r'^/\* (\d+)[^\n]*\*/\n\s+(0x[0-9a-f]+),\s*(?:/\*[^\n]*?\*/)?\s*(0x[0-9a-f]+),', s[s.index('TypeFormatString =') if 'TypeFormatString =' in s else 0:], re.M)}
    n = [0, 0]
    def fix(m):
        off = int(m[4], 16)
        if ' out' not in ' ' + m[2] or 'return' in m[2] or 'simple ref' in m[2] or ent.get(off, (0,))[0] not in (0x12, 0x13): return m[0]
        if ent.get(off - 4) == (0x11, 0x14):
            n[0] += 1
            return m[1] + m[2] + m[3] + 'NdrFcShort(0x%x),\t/* type offset = %d */' % (off - 4, off - 4)
        n[1] += 1
        print(f, 'left alone:', m[0].split('\n')[0], off)
        return m[0]
    s = re.sub(r'(NdrFcShort\(0x[0-9a-f]+\),\s*/\* flags: )([^*]*)(\*/\n[^\n]*stack offset[^\n]*\n\s*)NdrFcShort\((0x[0-9a-f]+)\),\s*/\* type offset = \d+ \*/', fix, s)
    open(f, 'w').write(s)
    print(f, 'corrected', n[0], 'left', n[1])
