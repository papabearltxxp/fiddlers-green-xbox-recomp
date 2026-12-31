"""After translation: let the 26 wrapped bodies resume at their catch continuation."""
import json,re,glob,sys
own=json.load(open('port/eh_owners.json')); M=json.load(open('port/eh_map.json'))
with open('port/src/lotd_eh_table.c','w') as f:
    a=sorted({x['addr'] for e in M for x in e['catch'] if x['cont']})
    f.write('#include <stdint.h>\n/* Generated: catch blocks that recover. */\nint lotd_eh_recovers(uint32_t va)\n{\n    switch (va) {\n'+''.join(f'    case 0x{x:08X}:\n' for x in a)+'        return 1;\n    }\n    return 0;\n}\n')
left=dict(own); bad=0
for p in glob.glob('port/src/recomp/gen/recomp_[0-9]*.c'):
    s=open(p,encoding='utf-8',newline='').read(); o=s
    for k in list(left):
        nm='sub_%s_gen'%k[2:]; m=re.search(r'^void %s\(void\)\s*\{'%nm,s,re.M)
        if not m: continue
        e=s.index('\n}',m.end()); body=s[m.end():e]; labs=left.pop(k)
        if 'lotd_eh_resume' in body: continue
        for c in labs:
            if not re.search(r'^\s*loc_%s:'%c[2:],body,re.M): print('NO LABEL',nm,c); bad=1
        i=body.index('(void)_fa;'); i=body.index('\n',i)+1
        ln=body[i:body.index('\n',i)]                       # "inherit caller's frame" line stays first
        if 'ebp' in ln: i+=len(ln)+1
        sw='    if (lotd_eh_resume) { uint32_t _r = lotd_eh_resume; lotd_eh_resume = 0; ebp = g_seh_ebp;'+''.join((' if (_r == 0x0003C1FCu) { eax = 0; goto loc_0003C1D6; }' if c=='0x0003C1D6' else f' if (_r == {c}u) goto loc_{c[2:]};') for c in labs)+' }\n'
        s=s[:m.end()]+body[:i]+sw+body[i:]+s[e:]
    if s!=o:
        if 'extern __declspec(thread) uint32_t lotd_eh_resume' not in s:
            q=s.index('void sub_'); q=s.rfind('\n',0,q)+1
            j=[x.end() for x in re.finditer(r'^#include.*\n',s,re.M)][-1]
            s=s[:j]+'extern __declspec(thread) uint32_t lotd_eh_resume;\n'+s[j:]
        open(p,'w',encoding='utf-8',newline='').write(s)
print('not found:',list(left)); sys.exit(bad or bool(left))
