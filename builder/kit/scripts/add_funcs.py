"""Adds the routines listed in port/extra_funcs.json ([start, end]) to the analysis result (run after tools.disasm)."""
import json,os
r=os.path.join(os.path.dirname(os.path.abspath(__file__)),'..'); p=r+'/xboxrecomp/tools/disasm/output/functions.json'
F=json.load(open(p)); have={int(f['start'],16) for f in F}; n=0
for v,e in json.load(open(r+'/port/extra_funcs.json')):
    v=int(v,16); end=int(e,16)
    if v in have or v==0x3003F or end<=v: continue
    n+=1; F.append({'start':'0x%08X'%v,'end':'0x%08X'%end,'size':end-v,'name':'sub_%08X'%v,'section':'.text','confidence':0.9,'detection_method':'table_target','num_instructions':max(1,(end-v)//3),'has_prologue':False,'calls_to':[],'called_by':[]})
F.sort(key=lambda f:int(f['start'],16)); json.dump(F,open(p,'w'),indent=2); print('added',n,'routines, now',len(F))
