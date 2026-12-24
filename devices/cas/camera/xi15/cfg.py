"""Đọc thư viện Hexagon và bản dịch ngược của nó (d.s trong thư mục hiện tại) thành từng gói lệnh."""
import struct,re,sys,os,collections
SO=os.environ['SKEL']
class So:
    def __init__(s,so=SO,dis='d.s'):
        s.d=open(so,'rb').read()
        # nạp ảnh: ánh xạ 1:1 (phdr offset==vaddr)
        s.syms={}; s.named={}
        symtab,strtab=0xb4,None
        dyn=struct.unpack_from('<I',s.d,28)[0]
        n=struct.unpack_from('<H',s.d,44)[0]
        s.ph=[struct.unpack_from('<8I',s.d,dyn+32*i) for i in range(n)]
        dy=[p for p in s.ph if p[0]==2][0]; D={}
        for i in range(0,dy[4],8):
            t,v=struct.unpack_from('<iI',s.d,dy[1]+i); D.setdefault(t,v)
        s.D=D; st=D[5]; sy=D[6]; s.symv=[]
        nsym=(struct.unpack_from('<I',s.d,D[4]+4)[0])
        for i in range(nsym):
            nm,v,sz,inf,oth,sh=struct.unpack_from('<IIIBBH',s.d,sy+16*i)
            e=s.d.index(b'\0',st+nm); name=s.d[st+nm:e].decode(); s.symv.append((name,v,sz,inf&15,sh))
            if sh and inf&15==2: s.named[v]=name
        s.rel=[]
        for t,l in ((7,8),(23,2)):
            for o in range(D[t],D[t]+D[l],12):
                a,inf,add=struct.unpack_from('<IIi',s.d,o); s.rel.append((a,inf&255,inf>>8,add))
        s.got={a:s.symv[y][0] for a,t,y,ad in s.rel if y and not s.symv[y][4]}
        s.mem=bytearray(max(p[2]+p[5] for p in s.ph if p[0]==1)+64)
        for p in s.ph:
            if p[0]==1: s.mem[p[2]:p[2]+p[4]]=s.d[p[1]:p[1]+p[4]]
        for a,t,y,ad in s.rel:
            v=ad if t==35 else s.symv[y][1]+(ad if y else 0)
            struct.pack_into('<I',s.mem,a,v&0xffffffff)
        s.pk={}; s.parse(dis)
        s.plt={}
        for a,p in list(s.pk.items()):
            m=[i for i in p[0] if i.startswith('r14 = add(pc,##')]
            if m and p[1] in s.pk and any('r28 = memw(r14+#0x0)' in i for i in s.pk[p[1]][0]):
                g=a+int(m[0].split('##')[1][:-1],0); s.plt[a]=s.got.get(g,s.named.get(struct.unpack_from('<I',s.mem,g)[0],hex(g)))
    def parse(s,dis):
        cur=None
        for l in open(dis):
            p=l.rstrip('\n').split('\t')
            if len(p)<3 or not re.match(r'\s*[0-9a-f]+:',p[0]): continue
            a=int(p[0].strip()[:-1],16); t=p[2][8:]+' '+' '.join(p[3:]); t=t.strip()
            if t.startswith('{') or cur is None: cur=[a,[]]
            t=t.lstrip('{').strip(); end='}' in t; el=re.findall(r':endloop(\d+)',t)
            t=t.split('}')[0]; t=re.sub(r'<<(#)',r'@@\1',t); t=re.sub(r'\s*<[^<>]*>','',t); t=t.replace('@@','<<')
            for u in t.split(';'):
                u=re.sub(r'\s+',' ',u).strip()
                if u and not u.startswith('immext') and u!='nop': cur[1].append(u)
            if end: s.pk[cur[0]]=(cur[1],a+4,''.join(el)); cur=None
    def tinst(s,a): return s.pk[a]
def tgt(i):
    m=re.search(r'\b(jump(?::n?t)?|call) (0x[0-9a-f]+)$',i); return int(m.group(2),16) if m else None
def flow(so,entry,ents):
    """các gói lệnh của một hàm, đi theo nhánh; nhảy sang đầu hàm khác = gọi đuôi"""
    seen=set(); st=[entry]; calls=set(); ind=[]; tail=set()
    while st:
        a=st.pop()
        if a in seen: continue
        seen.add(a); ins,nx,el=so.pk[a]; ft=True
        for i in ins:
            t=tgt(i)
            if i.startswith('call '): calls.add(t)
            elif i.startswith('loop'): st.append(int(re.search(r'\((0x[0-9a-f]+)',i).group(1),16))
            elif t is not None:
                if t in ents and t!=entry: tail.add(t)
                else: st.append(t)
                if i.startswith('jump'): ft=False
            elif i.startswith('callr'): ind.append((a,i))
            elif i in('dealloc_return',) or re.match(r'jumpr(:nt)? r\d+$',i):
                ft=False
                if 'r31' not in i and i!='dealloc_return': ind.append((a,i))
        if ft: st.append(nx)
    return seen,calls,ind,tail
