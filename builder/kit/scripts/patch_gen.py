"""Small, listed changes to the translated game code (run after eh_patch.py; safe to repeat)."""
import glob,os,re,sys
G=os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','port','src','recomp','gen')
P=[('sub_001C1862','eax + 0xC000;','eax + 0x100000; /* port: disk cache filled in 1 MB pieces, was 48 KB */'),
   ('sub_001C4B55','if (CMP_EQ(_fa, _fb)) goto loc_001C4B59;','if (CMP_EQ(_fa, _fb)) eax = 1; /* port: no Xbox network, do not wait 20 s for an address */'),
   ('sub_00379DD0','MEM32(eax + 0x100410) = edx;','(void)0; /* port: PC memory needs no flush; waiting for the answer cost every drawing hand-over */'),
   ('sub_00379EB0','MEM32(eax + 0x100410) = ecx;','(void)0; /* port: PC memory needs no flush; waiting for the answer cost every drawing hand-over */'),
   ('sub_00379FD0','MEM32(eax + 0x100410) = ecx;','(void)0; /* port: PC memory needs no flush; waiting for the answer cost every drawing hand-over */'),
   ('sub_00013197','    ecx = (uint32_t)(int32_t)SMEM16(eax + 0x10);','    { extern void lotd_pad(uint32_t, uint32_t, uint32_t); lotd_pad(ebx, MEM32(ebp + -24), eax); } /* port: keyboard, mouse buttons, round dead zone */\n    ecx = (uint32_t)(int32_t)SMEM16(eax + 0x10);'),
   ('sub_000BF7F7','    xmm0 = XMM_SCALAR(MEMF(ebp + 8)); /* movss */','    { extern void lotd_look_begin(uint32_t, float); lotd_look_begin(esi, MEMF(ebp + 8)); } /* port: camera */\n    xmm0 = XMM_SCALAR(MEMF(ebp + 8)); /* movss */'),
   ('sub_000BF7F7','loc_000BF838: ;','loc_000BF838: ;\n    { extern void lotd_look_end(uint32_t); lotd_look_end(esi); } /* port: camera */'),
   ('sub_0010129C','    fp_push(1.0); /* fld1 */\n    xmm1 = XMM_SCALAR(MEMF(ebp + 0x70)); /* movss */','    { extern double lotd_view_x(float, float), lotd_view_fov(double, float, float); MEMF(ebp + 0x74) = (float)lotd_view_fov(MEMF(ebp + 0x74), MEMF(ebp + 0x70), (float)(int32_t)eax); fp_push(lotd_view_x(MEMF(ebp + 0x70), (float)(int32_t)eax)); } /* port: wide picture, field of view */\n    xmm1 = XMM_SCALAR(MEMF(ebp + 0x70)); /* movss */'),
   ('sub_00013197','loc_000131CF: ;\n    eax = MEM32(ebp + -28);','loc_000131CF: ;\n    { extern void lotd_menu_mouse(uint32_t, uint32_t, uint32_t); lotd_menu_mouse(ebx, MEM32(ebp + -28), edi); } /* port: mouse in the menus */\n    eax = MEM32(ebp + -28);'),]
V='    (void)_fa; (void)_fb; (void)_fas; (void)_fbs;'
for fn,w in(('sub_00082B74','eax'),('sub_00082EEA','MEM32(esp + 0x18)'),('sub_00083A29','MEM32(esp + 0x20)'),('sub_000836CB','MEM32(esp + 4)')):   # draw, measure, draw wrapped, wrap into lines
    P.append((fn,V,V+'\n    { extern uint32_t lotd_text(uint32_t); %s = lotd_text(%s); } /* port: button prompts */'%(w,w)))
bad=0
for fn,a,b in P:
    done=False
    for p in glob.glob(G+'/recomp_[0-9]*.c'):
        s=open(p,encoding='utf-8',newline='').read(); m=re.search(r'^void %s\(void\)\r?\n\{'%fn,s,re.M)
        if not m: continue
        nl='\r\n' if '\r\n' in s[:2000] else '\n'; a=a.replace('\r\n','\n').replace('\n',nl); b=b.replace('\r\n','\n').replace('\n',nl)
        e=re.compile(r'\n\}').search(s,m.end()).start(); body=s[m.start():e]
        if b in body: done=True
        elif body.count(a)==1: open(p,'w',encoding='utf-8',newline='').write(s[:m.start()]+body.replace(a,b)+s[e:]); done=True
    print(fn,'ok' if done else 'NOT PATCHED'); bad|=not done
sys.exit(bad)
