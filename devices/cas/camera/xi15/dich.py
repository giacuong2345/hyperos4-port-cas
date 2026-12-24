"""Dịch mã Hexagon V68 + HVX trong libmialgo_bokeh_effect_cdsp_skel.so sang C, từng gói lệnh một."""
import sys,re
from cfg import *
BASE=0x10000
s=So(); T={}
for k in range(42):
    o=0x64c00+k*0x84; n=bytes(s.mem[o:o+0x80]).split(b'\0')[0].decode(); f=struct.unpack_from('<I',s.mem,o+0x80)[0]
    if f: T[n]=f
def hamlay(a,i):
    m=re.match(r'(?:if .*\) )?r\d+ = add\(pc,##(-?0x[0-9a-f]+)\)',i)
    if not m: return None
    g=a+int(m.group(1),16)
    if 0x49c0<=g<0x5a5ac: return g
    if 0x632d4<=g<0x643f0:
        v=struct.unpack_from('<I',s.mem,g)[0]
        if 0x49c0<=v<0x5a5ac: return v
def tim():
    R=set(T.values())|{0x59e70}; done={}
    while 1:
        ents=set(s.named)|set(s.plt)|R; todo=[f for f in R if f not in done]
        if not todo:
            # mã chưa ai trỏ tới (hàm gọi qua con trỏ): gói đầu mỗi khoảng trống là một đầu hàm
            phu=set().union(*(done[f][0] for f in done)); g=[a for a in sorted(s.pk) if a not in phu and a>=0x49c0 and a not in s.plt]
            g=[a for a in g if not re.fullmatch(r'nop',';'.join(s.pk[a][0]) or 'nop')]
            if not g: break
            R.add(g[0]); continue
        for f in todo:
            done[f]=flow(s,f,ents); R|={x for x in done[f][1]|done[f][3] if x not in s.plt}
            for a in done[f][0]:
                for i in s.pk[a][0]:
                    g=hamlay(a,i)
                    if g and g in s.pk: R.add(g)
    # quét lại với đủ đầu hàm
    ents=set(s.named)|set(s.plt)|R
    return {f:flow(s,f,ents) for f in R},ents
F,ENTS=tim(); EX=sorted(set(s.plt.values()))
num=r'#{1,2}(-?0x[0-9a-f]+|-?\d+)'
def imm(x): return str(int(x.lstrip('#'),0)&0xffffffff)+'u'
def simm(x): return str(int(x.lstrip('#'),0))
class G:                                              # một gói
    def __init__(g,a,ins): g.a=a; g.ins=ins; g.w={}; g.pre=[]; g.pp=[]; g.mid=[]; g.st=[]; g.post=[]; g.newv=set(); g.pw={}; g.br=[]; g.call=None; g.ret=None
class Tr:
    def __init__(t): t.use=set(); t.wr=set()
    def R(t,x):
        m=re.fullmatch(r'r(\d+):(\d+)',x)
        if m: t.use|={f'r{m[1]}',f'r{m[2]}'}; return f'((u64)r{m[1]}<<32|r{m[2]})'
        assert re.fullmatch(r'r\d+',x),x
        t.use.add(x); return x
    def V(t,x):
        m=re.fullmatch(r'v(\d+):(\d+)',x)
        if m: return f'((P){{{t.V("v"+m[2])},{t.V("v"+m[1])}}})'
        assert re.fullmatch(r'v\d+',x),x
        t.use.add(x); return t.g.cur.get(x,x)
    def Q(t,x): t.use.add(x); return x
    def tmp(t,x):                                    # biến chứa giá trị mới của thanh ghi
        t.use.add(x); t.wr.add(x); t.g.w[x]=1; return 'n_'+x
    def setR(t,d,e,c=None):
        m=re.fullmatch(r'r(\d+):(\d+)',d); k=f'if({c}) ' if c else ''
        if m: return f'{k}{{u64 _d={e}; {t.tmp("r"+m[2])}=(u32)_d; {t.tmp("r"+m[1])}=(u32)(_d>>32);}}'
        return f'{k}{t.tmp(d)}=(u32)({e});'
    def setV(t,d,e,c=None):
        m=re.fullmatch(r'v(\d+):(\d+)',d); k=f'if({c}) ' if c else ''
        if m: return f'{k}{{P _p={e}; {t.tmp("v"+m[2])}=_p.a; {t.tmp("v"+m[1])}=_p.b;}}'
        return f'{k}{t.tmp(d)}=(V)({e});'
    def pred(t,c):                                   # (!p0.new) → biểu thức
        m=re.fullmatch(r'(!?)p(\d)(\.new)?',c); t.use.add('p'+m[2]); v=('n_p' if m[3] else 'p')+m[2]
        if m[3]: assert 'p'+m[2] in t.g.pw,(hex(t.g.a),c)
        return f'{"!" if m[1] else ""}({v}&1)'
    def addr(t,x,vm=1):                                   # trong ngoặc mem*( ) → (địa chỉ, câu lệnh cập nhật)
        m=re.fullmatch(r'(r\d+)\+'+num,x)
        if m: return f'({t.R(m[1])}+{int(m[2],0)*vm&0xffffffff}u)',None
        m=re.fullmatch(r'(r\d+)\+\+'+num,x)
        if m: return t.R(m[1]),t.setR(m[1],f'{m[1]}+{int(m[2],0)*vm&0xffffffff}u')
        m=re.fullmatch(r'(r\d+)\+(r\d+)<<'+num,x)
        if m: return f'({t.R(m[1])}+({t.R(m[2])}<<{imm(m[3])}))',None
        m=re.fullmatch(r'r\d+',x)
        if m: return t.R(x),None
        raise Exception('addr '+x)
MT={'b':'s8','ub':'u8','h':'s16','uh':'u16','w':'u32','d':'u64'}; SZ={'b':'u8','h':'u16','w':'u32','d':'u64'}
CMP={'cmp.eq':'==','cmp.gt':'>','cmp.gtu':'>'}
TY={'b':'Vb','ub':'V','h':'Vh','uh':'Vuh','w':'Vw','uw':'Vuw'}
def cmpx(op,a,b):
    if op=='cmp.gt': return f'(s32)({a})>(s32)({b})'
    return f'(u32)({a}){CMP[op]}(u32)({b})'
def split(x):
    o=[];d=0;c=''
    for ch in x:
        if ch=='(':d+=1
        if ch==')':d-=1
        if ch==',' and d==0: o.append(c); c=''
        else: c+=ch
    return o+[c]
class H(Tr):
    def rhs(t,e,d):
        """vế phải vô hướng"""
        R=t.R
        def v(x): return (imm(x) if x.startswith('#') else R(x))
        if e.startswith('#'): return imm(e)
        if re.fullmatch(r'r\d+(:\d+)?',e): return R(e)
        if re.fullmatch(r'p\d',e): t.use.add(e); return e
        if e in('usr','c31:30','c15:14'): return '0'
        if e=='pc': return f'{t.g.a+BASE}u'
        m=re.fullmatch(r'(\+?[\w.]+)\((.*)\)(:[\w:]+)?',e)
        if not m: raise Exception('rhs '+e)
        op,ar,sf=m[1].lstrip('+'),split(m[2]),m[3] or ''
        def sub(x):
            q=re.fullmatch(r'(\w+)\((.*)\)',x)
            return '('+t.rhs(x,'r0')+')' if q else v(x)
        a=[x for x in ar]; dbl=':' in d
        if op=='add':
            if a[0]=='pc': return f'{(t.g.a+BASE+int(a[1].lstrip("#"),0))&0xffffffff}u'
            return f'{sub(a[0])}+{sub(a[1])}'
        if op=='sub': return f'{sub(a[0])}-{sub(a[1])}'
        if op=='and': return f'{sub(a[0])}&{sub(a[1])}'
        if op=='or': return f'{sub(a[0])}|{sub(a[1])}'
        if op=='asl': return f'{sub(a[0])}<<{imm(a[1])}'
        if op=='lsr': return f'{sub(a[0])}>>{imm(a[1])}'
        if op=='asr': return f'(u32)((s32){sub(a[0])}>>{imm(a[1])})'
        if op=='mpyi': return f'{sub(a[0])}*{sub(a[1])}'
        if op=='addasl': return f'{v(a[0])}+({v(a[1])}<<{imm(a[2])})'
        if op=='aslh': return f'{v(a[0])}<<16'
        if op=='abs': return f'(u32)((s32){v(a[0])}<0?-{v(a[0])}:{v(a[0])})'
        if op=='sxtb': return f'(u32)(s32)(s8){v(a[0])}'
        if op=='zxtb': return f'(u8){v(a[0])}'
        if op=='zxth': return f'(u16){v(a[0])}'
        if op=='vsplatb': return f'sxb4({v(a[0])})'
        if op=='setbit': return f'{v(a[0])}|1u<<{imm(a[1])}'
        if op=='clrbit': return f'{v(a[0])}&~(1u<<{imm(a[1])})'
        if op in('max','min'): return f'(u32)((s32){v(a[0])}{">" if op=="max" else "<"}(s32){v(a[1])}?{v(a[0])}:{v(a[1])})'
        if op in('maxu','minu'): return f'({v(a[0])}{">" if op=="maxu" else "<"}{v(a[1])}?{v(a[0])}:{v(a[1])})'
        if op=='mux': t.use.add(a[0]); return f'({a[0]}&1?{v(a[1])}:{v(a[2])})'
        if op in CMP: return f'({cmpx(op,v(a[0]),v(a[1]))})?1u:0u'
        if op=='extractu':
            w,o=int(a[1][1:],0),int(a[2][1:],0); return f'({R(a[0])}>>{o}&{(1<<w)-1}ull)'
        if op=='insert':
            w,o=int(a[1][1:],0),int(a[2][1:],0); k=((1<<w)-1)<<o&0xffffffff; return f'({R(d)}&~{k}u)|({v(a[0])}<<{o}&{k}u)'
        if op=='combine':
            if a[0].endswith('.l'): return f'{R(a[0][:-2])}<<16|(u16){R(a[1][:-2])}'
            return f'(u64)(u32){v(a[0])}<<32|(u32){v(a[1])}'
        if op=='mpyu': return f'(u64){v(a[0])}*{v(a[1])}'
        if op=='mpy': return f'(u64)((s64)(s32){v(a[0])}*(s32){v(a[1])})'
        if op in('sfadd','sfsub','sfmpy'): return f'UF(F({v(a[0])}){dict(sfadd="+",sfsub="-",sfmpy="*")[op]}F({v(a[1])}))'
        if op in('dfadd','dfsub'): return f'UD(D({R(a[0])}){"+" if op=="dfadd" else "-"}D({R(a[1])}))'
        if op=='dfmpyfix': return f'fixm({R(a[0])},{R(a[1])})'
        if op=='dfmpyll': return f'mll({R(a[0])},{R(a[1])})'
        if op=='convert_w2sf': return f'UF((float)(s32){v(a[0])})'
        if op=='convert_uw2sf': return f'UF((float){v(a[0])})'
        if op=='convert_w2df': return f'UD((double)(s32){v(a[0])})'
        if op=='convert_uw2df': return f'UD((double){v(a[0])})'
        if op=='convert_sf2df': return f'UD(F({v(a[0])}))'
        if op=='convert_df2sf': return f'UF((float)D({R(a[0])}))'
        if op=='convert_sf2w': return f'(u32)d2w(F({v(a[0])}))'
        if op=='convert_sf2uw': return f'd2uw(F({v(a[0])}))'
        if op=='convert_df2w': return f'(u32)d2w(D({R(a[0])}))'
        if op=='convert_df2uw': return f'd2uw(D({R(a[0])}))'
        if op in('vaslw','vlsrw','vasrw'):
            h,l=(R('r'+x.lstrip('r')) for x in a[0].split(':')); k=imm(a[1])
            f=(lambda x:f'{x}<<{k}') if op=='vaslw' else (lambda x:f'{x}>>{k}') if op=='vlsrw' else (lambda x:f'(u32)((s32){x}>>{k})')
            return f'(u64)(u32)({f(h)})<<32|(u32)({f(l)})'
        raise Exception('rhs '+e)
    def vrhs(t,d,e,acc=None):
        """vế phải véc tơ: trả biểu thức kiểu V hoặc P"""
        V=t.V; R=t.R; pd=':' in d
        e=e.replace(' ','')
        if re.fullmatch(r'v\d+',e): return V(e)
        m=re.fullmatch(r'(\w+)\((.*)\)((?:[:.]\w+)*)',e)
        if not m: raise Exception('v '+e)
        op,a,sf=m[1],m[2].split(','),m[3]; dt=d.split('.')[1] if '.' in d else ''
        A=[x.split('.')[0] for x in a]; ty=[(x.split('.')+[''])[1] for x in a]; 
        X=lambda i:V(A[i]); S=lambda i:R(A[i]); pr=lambda f:f'({{P _a={X(0)},_b={X(1)}; (P){{{f("_a.a","_b.a")},{f("_a.b","_b.b")}}};}})'
        t0=ty[0]; W=':' in A[0]
        dst=TY.get(dt)
        def acc2(lo,hi,ct):                          # cộng dồn hai nửa
            if acc: return f'({{P _x={acc}; (P){{(V)(({ct})_x.a+({ct})({lo})),(V)(({ct})_x.b+({ct})({hi}))}};}})'
            return f'(P){{(V)({lo}),(V)({hi})}}'
        if op in('vadd','vsub') :
            o='+' if op=='vadd' else '-'
            if pd and not W:                         # nới rộng
                k=8 if t0 in('b','ub') else 16
                if t0=='ub': f=lambda z,x:f'{z}8({x})'; ct='Vuh'
                elif t0=='h': f=lambda z,x:f'S{z}16({x})'; ct='Vuw'
                elif t0=='uh': f=lambda z,x:f'{z}16({x})'; ct='Vuw'
                else: raise Exception(e)
                g=[f'({ct}){f(z,X(0))}{o}({ct}){f(z,X(1))}' for z in 'EO']; return acc2(*g,ct)
            def one(x,y):
                u=t0 if t0.startswith('u') else 'u'+t0; q=TY[u]
                if not sf: return f'(V)(({q}){x}{o}({q}){y})'
                assert t0.startswith('u'),e
                if o=='+': return f'({{{q} _u=({q}){x},_s=_u+({q}){y}; (V)(_s|({q})(_s<_u));}})'
                return f'({{{q} _u=({q}){x},_w=({q}){y}; (V)((_u-_w)&({q})(_u>_w));}})'
            return pr(one) if W else one(X(0),X(1))
        if op in('vmax','vmin'): q=TY[t0]; return f'(V){"MAXV" if op=="vmax" else "MINV"}(({q}){X(0)},({q}){X(1)})'
        if op=='vabsdiff': return f'({{Vh _u=(Vh){X(0)},_w=(Vh){X(1)}; (V)SEL(_u>_w,(Vuh)_u-(Vuh)_w,(Vuh)_w-(Vuh)_u);}})'
        if op=='vabs': q=TY[t0]; u=TY['u'+t0]; return f'({{{q} _u=({q}){X(0)}; (V)SEL(_u<0,({u}){{}}-({u})_u,_u);}})'
        if op=='vxor': return f'{X(0)}^{X(1)}'
        if op=='vand':
            if A[0][0]=='q': return f'{t.Q(A[0])}&'+(X(1) if A[1][0]=='v' else f'spw({S(1)})')
            return f'{X(0)}&{X(1)}'
        if op=='vsplat': return f'{dict(b="spb",h="sph")[dt] if dt else "spw"}({S(0)})'
        if op in('valign','vlalign'):
            if a[2][0]=='#': k=int(a[2][1:],0); k=k if op=='valign' else 128-k; return f'valign({X(0)},{X(1)},{k})'
            k=f'({S(2)}&127)'; return f'valign({X(0)},{X(1)},{k if op=="valign" else "128-"+k})'
        if op=='vror': return f'vror({X(0)},{S(1)})'
        if op=='vmux': return f'SEL({t.Q(A[0])},{X(1)},{X(2)})'
        if op=='vswap': q=t.Q(A[0]); return f'(P){{SEL({q},{X(1)},{X(2)}),SEL({q},{X(2)},{X(1)})}}'
        if op=='vcombine': return f'(P){{{X(1)},{X(0)}}}'
        if op=='vshuff' and len(a)==3: return f'vshf({X(0)},{X(1)},{S(2)},0)'
        if op=='vdeal' and len(a)==3: return f'vshf({X(0)},{X(1)},{S(2)},1)'
        if op=='vshuff': return f'{"shb" if dt=="b" else "shh"}({X(0)})'
        if op=='vdeal': assert dt=='b'; return f'({{V _u={X(0)}; pk8(E8(_u),O8(_u));}})'
        if op=='vdelta': return f'vdel({X(0)},{X(1)},1)'
        if op=='vrdelta': return f'vdel({X(0)},{X(1)},0)'
        if op=='vlut32': x=f'vlut({X(0)},{X(1)},{S(2)})'; return f'{acc}|{x}' if acc else x
        if op=='prefixsum': return f'prefix({t.Q(A[0])})'
        if op=='vshuffe': return f'J{"8" if dt=="b" else "16"}({X(1)},{X(0)})'
        if op=='vshuffo':
            return f'(V)(O8({X(1)})|((Vuh){X(0)}&(u16)0xff00))' if dt=='b' else f'(V)(O16({X(1)})|((Vuw){X(0)}&0xffff0000u))'
        if op=='vpacke': return f'pk16((Vuw){X(1)},(Vuw){X(0)})'
        if op=='vpacko': return f'pk16(O16({X(1)}),O16({X(0)}))'
        if op=='vpack':
            if t0=='h': f=lambda x:f'CL(Vh,{x},(s16)0,(s16)255)'; return f'pk8((Vuh){f(X(1))},(Vuh){f(X(0))})'
            f=lambda x:f'CL(Vw,{x},0,65535)'; return f'pk16((Vuw){f(X(1))},(Vuw){f(X(0))})'
        if op=='vsat': f=lambda x:f'CL(Vh,{x},(s16)0,(s16)255)'; return f'J8({f(X(1))},{f(X(0))})'
        if op=='vround': f=lambda x:f'({{Vuw _u=(Vuw){x}; Vuw _r=(_u>>16)+(_u>>15&1u); _r-(_r>>16);}})'; return f'J16({f(X(1))},{f(X(0))})'
        if op=='vunpack': return f'{dict(ub="uub",b="usb",uh="uuh")[t0]}({X(0)})'
        if op=='vzxt': return f'(P){{(V)E8({X(0)}),(V)O8({X(0)})}}'
        if op in('vlsr','vasl') or (op=='vasr' and len(a)==2):
            k=f'({S(1)}&{31 if t0 in("w","uw") else 15})'; q=TY[t0] if op!='vasl' else TY['u'+t0]; ut='u16' if t0 in('h','uh') else 'u32'
            return f'(V)(({q}){X(0)}{"<<" if op=="vasl" else ">>"}({q})(({TY["u"+t0.lstrip("u")]}){{}}+({ut}){k}))'
        if op=='vasr':
            by=t0 in('h','uh'); k=f'_k'; q=TY[t0]; uq=TY['u'+t0.lstrip('u')]; el='u16' if by else 'u32'; rnd=':rnd' in sf; sat=':sat' in sf
            hdr=f'int _k={S(2)}&{7 if by else 15};'
            sh=f'({q})(({uq}){{}}+({el})_k)'
            def f(x):
                y=f'(({q}){x}>>{sh})'
                if rnd: y=f'({y}+({q})((({uq}){x}>>(({uq}){{}}+({el})(_k?_k-1:0)))&({uq})(({uq}){{}}+({el})(_k?1:0))))'
                return y
            if by:
                assert dt=='ub' and sat
                g=(lambda x:f'MINV((Vuh){f(x)},(Vuh){{}}+(u16)255)') if t0=='uh' else (lambda x:f'CL(Vh,{f(x)},(s16)0,(s16)255)')
                return f'({{{hdr} J8({g(X(1))},{g(X(0))});}})'
            if not sat: g=f
            elif dt=='h': g=lambda x:f'CL(Vw,{f(x)},-32768,32767)'
            elif t0=='uw': g=lambda x:f'MINV((Vuw){f(x)},(Vuw){{}}+65535u)'
            else: g=lambda x:f'CL(Vw,{f(x)},0,65535)'
            return f'({{{hdr} J16({g(X(1))},{g(X(0))});}})'
        if op=='vdmpy' and t0=='h' and ty[1]=='h': return f'vdmpyh({X(0)},{S(1)})'
        if op=='vdmpy' and t0=='ub':
            x=f'({{u32 _r={S(1)}; Vh _m=R2(Vh,rb(_r,0),rb(_r,2)),_n=R2(Vh,rb(_r,1),rb(_r,3)); Vuh _u=(Vuh)E8({X(0)})*(Vuh)_m+(Vuh)O8({X(0)})*(Vuh)_n; _u;}})'
            return f'(V)((Vuh){acc}+{x})' if acc else f'(V){x}'
        if op=='vtmpy': return f'({{u32 _r={S(1)}; Vuh _m=R2(Vuh,rb(_r,0),rb(_r,2)),_n=R2(Vuh,rb(_r,1),rb(_r,3)); P _a={X(0)}; (P){{(V)(E8(_a.a)*_m+O8(_a.a)*_n+E8(_a.b)),(V)(O8(_a.a)*_m+E8(_a.b)*_n+O8(_a.b))}};}})'
        if op=='vmpa':
            u=ty[1]=='ub'; g=lambda k:f'(u32){"rub" if u else "rb"}(_r,{k})'
            if t0=='ub': z='8';ct='Vuh'; c=lambda k:f'(u16){g(k)}'
            elif t0=='uh': z='16';ct='Vuw'; c=g
            else: z='S16';ct='Vuw'; c=g
            E_=lambda x,h:(f'{h}{z}({x})' if z!='S16' else f'({ct})S{h}16({x})')
            lo=f'{E_("_a.a","E")}*{c(0)}+{E_("_a.b","E")}*{c(1)}'; hi=f'{E_("_a.a","O")}*{c(2)}+{E_("_a.b","O")}*{c(3)}'
            return f'({{u32 _r={S(1)}; P _a={X(0)}; {acc2(lo,hi,ct)};}})'
        if op=='vmpy' and t0=='ub':
            if A[1][0]=='r':
                u='rub' if ty[1]=='ub' else 'rb'
                return f'({{u32 _r={S(1)}; Vuh _m=R2(Vuh,{u}(_r,0),{u}(_r,2)),_n=R2(Vuh,{u}(_r,1),{u}(_r,3)); V _a={X(0)}; {acc2("E8(_a)*_m","O8(_a)*_n","Vuh")};}})'
            return acc2(f'E8({X(0)})*E8({X(1)})',f'O8({X(0)})*O8({X(1)})','Vuh')
        if op=='vmpy':
            k={'h':'S','uh':''}; f=lambda i,h:f'(Vuw){k[ty[i]]}{h}16({X(i)})'
            if A[1][0]=='r':
                c='s16' if ty[1]=='h' else 'u16'; return f'({{u32 _r={S(1)}; {acc2(f(0,"E")+f"*(u32)({c})_r",f(0,"O")+f"*(u32)({c})(_r>>16)","Vuw")};}})'
            return acc2(f(0,'E')+'*'+f(1,'E'),f(0,'O')+'*'+f(1,'O'),'Vuw')
        if op=='vmpyi': return f'(V)((Vuh){X(0)}*(Vuh){X(1)})'
        if op=='vmpyio': return f'(V)((Vuw){X(0)}*(Vuw)SO16({X(1)}))'
        if op=='vmpye': return f'mpye({X(0)},{X(1)})'
        if op=='vmpyo' and acc: return f'mpyo_acc({acc},{X(0)},{X(1)})'
        raise Exception('v '+e)
    def packet(t,a,ins):
        g=t.g=G(a,ins); g.cur={}; out=[]
        # biết trước vị từ được ghi trong gói
        for i in ins:
            m=re.match(r'p(\d) = ',i)
            if m: g.pw['p'+m[1]]=0
        # 1. vị từ
        for i in ins:
            m=re.fullmatch(r'(p\d) = (.*)',i)
            if not m: continue
            d,e=m[1],m[2]; neg=e.startswith('!') ; e=e.lstrip('!')
            def v(x): return imm(x) if x[0]=='#' else t.R(x)
            q=re.fullmatch(r'([\w.]+)\((.*)\)',e)
            if not q: x=f'(u8){t.R(e)}' if e[0]=='r' else (t.use.add(e) or e)
            else:
                op,ar=q[1],split(q[2])
                pv=lambda z:(t.use.add(z.lstrip('!')) or ('(u8)~' if z[0]=='!' else '')+z.lstrip('!'))
                if op=='not': x=f'(u8)~{pv(ar[0])}'
                elif op in('and','or') and 'and(' in ar[1]: k=split(ar[1][4:-1]); x=f'{pv(ar[0])}&{pv(k[0])}&{pv(k[1])}'
                elif op in('and','or'): x=f'{pv(ar[0])}{"&" if op=="and" else "|"}{pv(ar[1])}'
                else:
                    if op in CMP: b=cmpx(op,v(ar[0]),v(ar[1]))
                    elif op=='tstbit': b=f'{v(ar[0])}>>{imm(ar[1])}&1'
                    elif op=='bitsclr': b=f'({v(ar[0])}&{v(ar[1])})==0'
                    elif op[:2] in('sf','df'):
                        c='F' if op[0]=='s' else 'D'; x0,x1=f'{c}({t.R(ar[0])})',f'{c}({t.R(ar[1])})'; k=op[6:]
                        b=f'{x0}!={x0}||{x1}!={x1}' if k=='uo' else x0+{'eq':'==','gt':'>','ge':'>='}[k]+x1
                    else: raise Exception(i)
                    x=f'({"!" if neg else ""}({b}))?255:0'; neg=False
            assert not neg,i
            first=not g.pw[d]; g.pw[d]=1; t.use.add(d); t.wr.add(d); g.w[d]=1
            out.append(f'n_{d}={x};' if first else f'n_{d}&={x};')
        rest=[i for i in ins if not re.match(r'p\d = ',i)]
        # 2. nạp véc tơ .cur/.tmp trước, vì lệnh khác trong gói dùng ngay
        def isld(i): return re.match(r'(?:if \(([^)]*)\) )?(v\d+)(\.cur|\.tmp) = vmem\((.*)\)$',i)
        cur=[(i,isld(i)) for i in rest if isld(i)]
        for i,m in cur:
            ad,up=t.addr(m[4],128); assert not m[1],i
            out.append(f'V c_{m[2]}=VL({ad});')
            if up: out.append(up)
            if m[3]=='.cur': out.append(f'{t.tmp(m[2])}=c_{m[2]};')
        for i,m in cur: g.cur[m[2]]='c_'+m[2]; t.use.add(m[2])
        rest=[i for i in rest if not isld(i)]
        st=[]
        for i in rest:
            c=None; b=i
            if b in('dealloc_return','deallocframe'):
                out.append('{u32 _f=r30;'+f'{t.tmp("r30")}=LD(u32,_f); {t.tmp("r31")}=LD(u32,_f+4); {t.tmp("r29")}=_f+8;}}'); t.use|={'r30','r31','r29'}
                if b=='dealloc_return': g.br.append('return')
                continue
            m=re.fullmatch(r'allocframe\('+num+r'\)',b)
            if m: st.append('ST(u32,r29-8,r30); ST(u32,r29-4,r31);'); out.append(f'{t.tmp("r30")}=r29-8; {t.tmp("r29")}=r29-8-{imm(m[1])};'); t.use|={'r29','r30','r31'}; continue
            m=re.fullmatch(r'(loop[01])\((0x[0-9a-f]+),(.*)\)',b)
            if m: k=m[1][4]; t.use.add('lc'+k); g.post.append(f'lc{k}={imm(m[3]) if m[3][0]=="#" else t.R(m[3])};' ); continue
            if b.startswith('l2fetch'): continue
            m=re.fullmatch(r'call (0x[0-9a-f]+)',b)
            if m: g.call=int(m[1],16); continue
            m=re.fullmatch(r'callr (r\d+)',b)
            if m: g.call=t.R(m[1]); continue
            m=re.fullmatch(r'if \((!?)(cmp\.\w+)\((.*?),(.*?)\)\) jump:n?t (0x[0-9a-f]+)',b)
            if m:
                w=lambda x:('n_'+x[:-4] if x.endswith('.new') else imm(x) if x[0]=='#' else t.R(x)); g.br.append((f'{m[1]}({cmpx(m[2],w(m[3]),w(m[4]))})',int(m[5],16))); continue
            m=re.fullmatch(r'(?:if \((.*?)\) )?jump(?::n?t)? (0x[0-9a-f]+)',b)
            if m: g.br.append((t.pred(m[1]) if m[1] else None,int(m[2],16))); continue
            m=re.fullmatch(r'(?:if \((.*?)\) )?jumpr(?::n?t)? r31',b)
            if m: g.br.append((t.pred(m[1]),'ret') if m[1] else 'return'); continue
            m=re.fullmatch(r'jumpr (r\d+)',b)
            if m: g.br.append((None,'*'+t.R(m[1]))); continue
            m=re.fullmatch(r'if \((!?q\d)\) (.*)',b); qc=None
            if m: qc=m[1]; b=m[2]
            else:
                m=re.fullmatch(r'if \((!?p\d(?:\.new)?)\) (.*)',b)
                if m: c=t.pred(m[1]); b=m[2]
            k=f'if({c}) ' if c else ''
            if b=='vhist' or b.startswith('vhist('):
                assert cur; q=t.Q(b[6:-1]) if '(' in b else '~(V){}'
                t.use|={f'v{x}' for x in range(32)}; 
                out.append('{V _h[32]={'+','.join(f'v{x}' for x in range(32))+f'}}; hist(_h,{list(g.cur.values())[0]},{q}); '+' '.join(f'{t.tmp(f"v{x}")}=_h[{x}];' for x in range(32))+'}'); continue
            m=re.fullmatch(r'vtmp\.h = vgather\((r\d+),(m\d),(v\d+)\.h\)\.h',b)
            if m: g.ga=(t.R(m[1]),m[2],t.V(m[3])); t.use.add(m[2]); continue
            m=re.fullmatch(r'(m\d) = (r\d+)',b)
            if m: t.wr.add(m[1]); t.use.add(m[1]); g.post.append(f'{m[1]}={t.R(m[2])};'); continue
            # ghi bộ nhớ
            m=re.fullmatch(r'(vmemu?)\((.*?)\) = (vtmp|v\d+)(\.new)?',b)
            if m:
                ad,up=t.addr(m[2],128)
                if up: out.append(k+up if not c else f'if({c}) {{{up}}}')
                if m[3]=='vtmp': st.append(('GA',ad)); continue
                x='n_'+m[3] if m[4] else t.V(m[3])
                if qc: q=t.Q(qc.lstrip('!')); st.append(f'VSQ({ad},{"~" if qc[0]=="!" else ""}{q},{x});')
                else: st.append(f'{k}{"VSU" if m[1]=="vmemu" else "VSA"}({ad},{x});')
                continue
            m=re.fullmatch(r'mem([bhwd])\((.*?)\) (\+?=) (.*)',b)
            if m:
                ad,up=t.addr(m[2]); x=m[4]; ty=SZ[m[1]]
                if up: out.append(f'{k}{{{up}}}')
                x='n_'+x[:-4] if x.endswith('.new') else imm(x) if x[0]=='#' else t.R(x)
                st.append(f'{k}ST({ty},{ad},{x if m[3]=="=" else f"LD({ty},{ad})+{x}"});'); continue
            m=re.fullmatch(r'memw_locked\((r\d+),(p\d)\) = (r\d+)',b)
            if m: t.wr.add(m[2]); t.use|={m[2],'ll'}; g.post.append(f'{{u32 _e=ll; {m[2]}=__atomic_compare_exchange_n((u32*)(M+{t.R(m[1])}),&_e,{t.R(m[3])},0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST)?255:0;}}'); continue
            m=re.fullmatch(r'(r\d+) = memw_locked\((r\d+)\)',b)
            if m: t.use.add('ll'); out.append(f'll=__atomic_load_n((u32*)(M+{t.R(m[2])}),__ATOMIC_SEQ_CST); {t.tmp(m[1])}=ll;'); continue
            m=re.fullmatch(r'(r[\d:]+) = mem(ub|uh|[bhwd])\((.*)\)',b)
            if m:
                ad,up=t.addr(m[3]); ld=f'LD({MT[m[2]]},{ad})'; ld=f'(u32)(s32){ld}' if m[2] in 'bh' else ld
                out.append((f'{k}{{{up}}} ' if up else '')+t.setR(m[1],ld,c)); continue
            m=re.fullmatch(r'(v\d+) = (vmemu?)\((.*)\)',b)
            if m:
                ad,up=t.addr(m[3],128)
                if up: out.append(f'{k}{{{up}}}')
                out.append(t.setV(m[1],f'{"VU" if m[2]=="vmemu" else "VL"}({ad})',c)); continue
            # vị từ véc tơ
            m=re.fullmatch(r'(q\d) ([&|]?)= (.*)',b)
            if m:
                e=m[3].replace(' ',''); d=m[1]; q=re.fullmatch(r'([\w.]+)\((.*)\)',e); op,ar=q[1],q[2].split(',')
                if op.startswith('vcmp'):
                    A=[x.split('.') for x in ar]; y=TY[A[0][1]]; x=f'(V)(({y}){t.V(A[0][0])}{">" if op.endswith("gt") else "=="}({y}){t.V(A[1][0])})'
                elif op=='vsetq': x=f'qset({t.R(ar[0])}&127)'
                elif op=='vsetq2': x=f'qset((({t.R(ar[0])}-1)&127)+1)'
                elif op=='vand': x=f'(V)(({t.V(ar[0])}&spw({t.R(ar[1])}))!=0)'
                elif op=='not': x=f'~{t.Q(ar[0])}'
                else: x=f'{t.Q(ar[0])}{"&" if op=="and" else "|"}'+('~' if ar[1][0]=='!' else '')+t.Q(ar[1].lstrip('!'))
                if m[2]: x=f'{t.Q(d)}{m[2]}({x})'
                out.append(f'{t.tmp(d)}={x};'); continue
            m=re.fullmatch(r'vshuff\((v\d+),(v\d+),(r\d+)\)',b)
            if m: out.append(f'{{P _s=vshf({t.V(m[1])},{t.V(m[2])},{t.R(m[3])},0); {t.tmp(m[1])}=_s.b; {t.tmp(m[2])}=_s.a;}}'); continue
            m=re.fullmatch(r'(r\d+) = vextract\((v\d+),(r\d+)\)',b)
            if m: out.append(f'{t.tmp(m[1])}=((Vuw){t.V(m[2])})[({t.R(m[3])}&127)>>2];'); continue
            # véc tơ
            m=re.fullmatch(r'(v[\d:]+)(\.\w+)? ([+\-|]?)= (.*)',b)
            if m:
                d,dt,ac,e=m[1],m[2] or '',m[3],m[4]
                if qc:
                    q=t.Q(qc.lstrip('!')); qq=('~' if qc[0]=='!' else '')+q; out.append(t.setV(d,f'SEL({qq},(Vuw){t.V(d)}{ac}(Vuw){t.V(e.split(".")[0])},{t.V(d)})')); continue
                out.append(t.setV(d,t.vrhs(d+dt,e,t.V(d) if ac else None),c)); continue
            # vô hướng
            m=re.fullmatch(r'(r[\d:]+) ([+\-|]?)= (.*)',b)
            if m:
                d,ac,e=m[1],m[2],m[3]
                if 'dfmpylh' in e: a_=split(e[8:-1]); x=f'{t.R(d)}+(((u64)(u32){t.R(a_[0])}*(0x100000u|((u32)({t.R(a_[1])}>>32)&0xfffffu)))<<1)'
                elif 'dfmpyhh' in e: a_=split(e[8:-1]); x=f'UD(D({t.R(a_[0])})*D({t.R(a_[1])}))'
                else: x=t.rhs(e,d); x=f'{t.R(d)}{ac}({x})' if ac else x
                out.append(t.setR(d,x,c)); continue
            raise Exception('chưa biết: '+hex(a)+' '+i)
        for x in st:
            if isinstance(x,tuple): r,mm,v=g.ga; x=f'gather({r},{mm},{v},{x[1]});'
            out.append(x)
        return out,g
def vong(f,pk):
    """điểm quay lại của vòng lặp phần cứng tại mỗi gói (lan theo luồng)"""
    IN={k:{} for k in '01'}
    for k in '01':
        st=[(f,frozenset())]; seen={}
        while st:
            a,v=st.pop(); old=seen.get(a)
            if old is not None and v<=old: continue
            v=v|(old or frozenset()); seen[a]=v; ins,nx,el=s.pk[a]; o=v
            for i in ins:
                m=re.match(r'loop'+k+r'\((0x[0-9a-f]+)',i)
                if m: o=frozenset([int(m[1],16)])
            suc=[]; ft=True
            for i in ins:
                x=tgt(i)
                if x and not i.startswith('call'):
                    if x in pk: suc.append(x)
                    if i.startswith('jump'): ft=False
                elif i=='dealloc_return' or re.match(r'jumpr(:nt)? r\d+$',i): ft=False
            if ft and nx in pk: suc.append(nx)
            if k in el: suc+=list(o)
            for x in suc: st.append((x,o))
        IN[k]=seen
    return IN
def ham(f):
    pk,_,_,_=F[f]; t=H(); body=[]; L={}
    order=sorted(pk); lab=set([f]); loops={'0':set(),'1':set()}
    for a in order:
        for i in s.pk[a][0]:
            m=re.match(r'loop([01])\((0x[0-9a-f]+)',i)
            if m: loops[m[1]].add(int(m[2],16)); lab.add(int(m[2],16))
            x=tgt(i)
            if x and not i.startswith('call') and x in pk: lab.add(x)
    sa=vong(f,pk)
    for n,a in enumerate(order):
        ins,nx,el=s.pk[a]; out,g=t.packet(a,ins); c=[]
        c.append(''.join(f'u32 n_{r}={r};' if r[0]=='r' else f'u8 n_{r}={r};' if r[0]=='p' else f'V n_{r}={r};' for r in sorted(g.w)))
        c+=out; c+=g.post
        # điều kiện nhánh dùng giá trị cũ nên tính trước khi chốt
        br=[]
        for k,b in enumerate(g.br):
            if b=='return': br.append(('','ret')); continue
            if isinstance(b,tuple) and b[0]: c.append(f'int b{k}={b[0]};'); br.append((f'if(b{k}) ',b[1]))
            else: br.append(('', 'ret' if b=='return' else b[1]))
        c.append(''.join(f'{r}=n_{r};' for r in sorted(g.w)))
        if g.call is not None:
            if isinstance(g.call,str): c.append(f'{{u32 _t={"n_" if 0 else ""}{g.call}; SPILL hx_call(c,_t); FILL}}') if g.call not in g.w else c.append('#error callr')
            else: c.append(f'SPILL {ten(g.call)}; FILL')
        done=False
        for cc,x in br:
            if isinstance(x,str) and x[0]=='*': c.append(f'{{SPILL hx_call(c,{x[1:]}); return;}}')
            elif x=='ret': c.append(cc+'{SPILL return;}')
            elif x in pk and not (x in ENTS and x!=f): c.append(f'{cc}goto L{x:x};')
            else: c.append(f'{cc}{{SPILL {ten(x)}; return;}}')
            if not cc: done=True
        if el:
            assert not done or True
            for k in el:
                cand=sa[k].get(a,set()); assert len(cand)==1,(hex(a),el,[hex(x) for x in cand]); x=min(cand); c.append(f'if(lc{k}>1) {{lc{k}--; goto L{x:x};}}')
                t.use.add('lc'+k)
        nxt=order[n+1] if n+1<len(order) else None
        if not done and nxt!=nx: c.append(f'goto L{nx:x};'); lab.add(nx)
        body.append((a,f'TR({a})'+'{'+' '.join(x for x in c if x)+'}',ins))
    rg=sorted((x for x in t.use if x[0] in 'rvqm' and x[1:].isdigit()),key=lambda x:(x[0],int(x[1:]))); ps=sorted(x for x in t.use if x[0]=='p')
    def ty(x): return 'V' if x[0] in 'vq' else 'u32'
    fil=lambda x:f'c->{x[0]}[{x[1:]}]'
    h=f'// {s.named.get(f,"?")}\nvoid f_{f:x}(C *restrict c){{\n'
    h+='#undef SPILL\n#undef FILL\n#define SPILL '+' '.join(f'{fil(x)}={x};' for x in rg+ps if x in t.wr)+'\n#define FILL '+' '.join(f'{x}={fil(x)};' for x in rg+ps)+'\n'
    for x in rg+ps: h+=f'{ty(x) if x[0]!="p" else "u8"} {x}={fil(x)}; '
    h+='u32 lc0=0,lc1=0,ll=0; (void)lc0;(void)lc1;(void)ll;\n'
    if order[0]!=f: h+=f'goto L{f:x};\n'
    for a,x,ins in body: h+=(f'L{a:x}: ' if a in lab else '')+x+'\n'
    return h+'}\n'
def ten(x): return f'ext_{s.plt[x]}(c)' if x in s.plt else f'f_{x:x}(c)'
if __name__=='__main__':
    dau='#include "hx.h"\n#ifdef VET\nvoid vet(C*,u32);\n#define TR(a) SPILL vet(c,a);\n#else\n#define TR(a)\n#endif\n'+''.join(f'void ext_{n}(C*);' for n in EX)+'\n'+''.join(f'void f_{f:x}(C*);' for f in sorted(F))+'\n'; bad=[]; ra=[]
    for f in sorted(F):
        try: ra.append(ham(f))
        except Exception as e:
            bad.append((hex(f),repr(e)[:200]))
            if len(sys.argv)>2: raise
    o='void lac(u32);void hx_call(C*c,u32 a){switch(a){'+''.join(f'case {f+BASE}u:f_{f:x}(c);return;' for f in sorted(F))+''.join(f'case {0x8000+16*i}u:ext_{n}(c);return;' for i,n in enumerate(EX))+f'}}lac(a);}}\n'
    N=16; nh=[[] for _ in range(N)]; kt=[0]*N
    for x in sorted(ra,key=len,reverse=True): k=kt.index(min(kt)); nh[k].append(x); kt[k]+=len(x)
    for k in range(N): open(f'{sys.argv[1]}/o{k}.c','w').write(dau+''.join(nh[k])+(o if k==0 else ''))
    if bad: sys.exit(f'[LOI] xi15: không dịch được {len(bad)} hàm: {bad[:5]}')
    print(len(F),'hàm',sum(kt),'byte; lỗi',len(bad),bad[:12])
    # ảnh dữ liệu đã dời địa chỉ
    im=bytearray(s.mem)
    for a,t_,y,ad in s.rel:
        v=(ad if t_==35 else s.symv[y][1]+ad if s.symv[y][4] else 0)
        if v: v+=BASE
        elif t_!=35 and s.symv[y][0] in EX: v=0x8000+16*EX.index(s.symv[y][0])
        struct.pack_into('<I',im,a,v)
    open('anh.bin','wb').write(im)
