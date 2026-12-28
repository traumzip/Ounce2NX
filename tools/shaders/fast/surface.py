"""Surface shaders that do less for the same picture: parts of the shared lighting are only worked out where they count.
opt(text, rules) -> (text, {rule: how often it fitted}). Works on the tree of ir.py, so it fits every shader made from the game's template.
Exact rules (same picture): sun, fog, tint, spec, sky, lamps, power, rim, over, zero. Close ones: rough (far too dull to see a glint or a mirror image), mats (second ground material only where it shows)."""
import re,sys
from tree import *
import tree as ir
def P_(t): return pe(t)
W=lambda e: e[0]=='i' and e[1].startswith('W_')
class Opt:
    def __init__(s,t):
        s.sh=Shader(t); s.body=s.sh.body; s.n={}; s.shadow=set(re.findall(r'uniform sampler2DArrayShadow (\w+);',s.sh.head)); s.index()
    def index(s):
        """one: temp -> expression, for temps set exactly once"""
        c={}; s.one={}
        for x in every(s.body):
            if x[0] in ('=','p'): c[x[1]]=c.get(x[1],0)+(1 if x[0]=='=' else 2)
        for x in every(s.body):
            if x[0]=='=' and c[x[1]]==1: s.one[x[1]]=x[2]
    def res(s,e):
        k=0
        while e[0]=='i' and e[1].startswith('temp_') and int(e[1][5:]) in s.one and k<50: e=s.one[int(e[1][5:])]; k+=1
        return e
    def same(s,a,b,d=0):
        if a==b: return True
        if d>12: return False
        a,b=s.res(a),s.res(b)
        if a==b: return True
        if a[0]!=b[0] or len(a)!=len(b) or a[0] in 'ni': return False
        return all(s.same(x,y,d+1) if isinstance(x,tuple) and isinstance(y,tuple) else x==y for x,y in zip(a[1:],b[1:]))
    def m(s,p,e,b):
        """ways the pattern p fits e; W_x stands for anything (the same each time), seen through temps"""
        if W(p):
            if p[1] in b:
                if s.same(b[p[1]],e): yield b
            else: yield dict(b,**{p[1]:e})
            return
        if p[0]=='n':
            x,y=num(p),num(s.res(e))
            if x and y and x[1]==y[1]: yield b
            return
        if p[0]=='i':
            if p==e or p==s.res(e): yield b
            return
        e=s.res(e)
        if e[0]!=p[0] or len(e)!=len(p): return
        if p[0]=='u':
            if e[1]==p[1]: yield from s.m(p[2],e[2],b)
            return
        if p[0]=='b':
            if e[1]!=p[1]: return
            yield from s.seq(p[2:],e[2:],b)
            if p[1] in '+*': yield from s.seq(p[2:],(e[3],e[2]),b)
            return
        if p[0]=='c':
            if e[1]!=p[1]: return
            yield from s.seq(p[2:],e[2:],b)
            if p[1]=='fma': yield from s.seq(p[2:],(e[3],e[2],e[4]),b)
            elif p[1] in('min','max'): yield from s.seq(p[2:],(e[3],e[2]),b)
            return
        if p[0]=='f':
            if e[2]==p[2]: yield from s.m(p[1],e[1],b)
            return
        yield from s.seq(p[1:],e[1:],b)
    def seq(s,P,E,b):
        if not P: yield b; return
        for c in s.m(P[0],E[0],b): yield from s.seq(P[1:],E[1:],c)
    def fit(s,p,e,b=None): return next(s.m(p,e,b or {}),None)
    # -- finding
    def find(s,p,S=None,b=None,top=True):
        """[(statement, expression, bindings)] of every place in S (nested blocks too) where p fits, outermost first."""
        out=[]
        def go(e,st):
            if e[0] in 'ni': return
            f=s.fit(p,e,b) if e[0]==p[0] and (len(e)<2 or not isinstance(p[1],str) or e[1]==p[1]) else None
            if f is not None: out.append((st,e,f)); return
            for x in e[1:]:
                if isinstance(x,tuple): go(x,st)
        for st in every(S if S is not None else s.body):
            for e in exprs(st): go(e,st)
        return out
    # -- changing
    def swap(s,st,old,new):
        def f(e):
            if e==old: return new
            if e[0] in 'ni': return e
            return tuple(f(x) if isinstance(x,tuple) else x for x in e)
        for i in range(1,len(st)):
            if isinstance(st[i],tuple): st[i]=f(st[i])
    def pull(s,S,st,e,ty='float'):
        """Gives the part e of statement st (directly in S) a name of its own, set just before; returns the temp's number."""
        if e[0]=='i' and e[1].startswith('temp_') and int(e[1][5:]) in s.one: return int(e[1][5:])
        if st[0]=='=' and st[2]==e: return st[1]
        n=s.sh.new(ty); i=next(k for k,x in enumerate(S) if x is st); s.swap(st,e,T(n)); S.insert(i,['=',n,e]); s.one[n]=e; return n
    def guard(s,S,V,cond,els,after=frozenset(),least=0,both=None):
        """In the block S: works out the temps V (and all that only they need) only where cond holds; else they are els[v].
        after: temps read behind S. both: for the block, a function on its statements. Returns the list of statements inside, or None when it can't be."""
        V=list(dict.fromkeys(V)); rd=[used([x],set()) for x in S]; df=[defs([x],set()) for x in S]; Dv={}
        for i,d in enumerate(df):
            for t in d: Dv.setdefault(t,[]).append(i)
        s.why=''
        if any(len(Dv.get(v,()))!=1 for v in V): s.why='set %s'%[len(Dv.get(v,())) for v in V]; return None
        pure=[x[0]=='=' and not effect(x[2]) or x[0]=='if' and plain(x) for x in S]; rds={}
        for i,u in enumerate(rd):
            for t in u: rds.setdefault(t,set()).add(i)
        kept=set(cond_t(cond))
        for v in V:
            if v in els: temps(els[v],kept)
        E={Dv[v][0] for v in V}
        if not all(pure[i] for i in E): s.why='not plain'; return None
        for i in E:
            if df[i]-set(V) and any(t in after or rds.get(t,set())-E for t in df[i]-set(V)): s.why='more values'; return None
        ch=True
        while ch:
            ch=False
            for i in range(len(S)-1,-1,-1):
                if i in E or not pure[i] or not df[i]: continue
                if all(t not in after and all(j in E for j in rds.get(t,set())|set(Dv[t])-{i}) and t not in kept for t in df[i]) and any(rds.get(t) for t in df[i]): E.add(i); ch=True
        I=sorted(E); inside=[S[i] for i in I]
        if least and sum(weight(x) for x in inside)<least: return None
        need=cond_t(cond); inn=set()
        for i in I: need|=rd[i]
        ed=set()
        for i in I: ed|=df[i]
        need-=ed
        if cond_t(cond)&ed: s.why='condition inside'; return None
        for v in V: need|=set().union(*[temps_(els[v])]) if v in els else set()
        node=['if',cond,inside,[['=',v,els[v]] for v in V if v in els]]
        def reach(t,i): # the statements before i that may have set t
            for j in range(i-1,-1,-1):
                if t in df[j]:
                    yield j
                    if S[j][0]=='=': return
        anc=set(); seen=set(); st=[(t,i) for i in I for t in rd[i]]+[(t,max(I)) for t in need-set().union(*[rd[i] for i in I])]
        while st: # what must come before
            t,i=st.pop()
            if (t,i) in seen: continue
            seen.add((t,i))
            for j in reach(t,i):
                if j not in E and j not in anc: anc.add(j); st+=[(u,j) for u in rd[j]]
        dep=set(); vs=set()
        for i in range(len(S)): # what must come behind
            if i in E: vs|=df[i]
            elif rd[i]&vs: dep.add(i); vs|=df[i]
            elif S[i][0]=='=': vs-=df[i]
        if anc&dep: s.why='circle '+' | '.join(str(S[i][1])[:30] for i in sorted(anc&dep)[:6]); return None
        last=max(anc,default=-1); out=[]; held=[]; done=False; first=min(dep,default=len(S)); at=max(last+1,min(I)) # as early as its parts allow, not before the first of them
        for i in range(len(S)+1):
            if not done and i>last and (i>=at) and (i>=first or i>max(I) or i==len(S)): out.append(node); out+=[S[j] for j in held]; done=True; moved=[(j,i) for j in held]
            if i==len(S): break
            if i in E: continue
            if i in dep and not done: held.append(i); continue
            out.append(S[i])
        # nothing may have passed over a statement it touches
        pos={id(x):k for k,x in enumerate(out)}; pn=pos[id(node)]
        def where(i): return pn if i in E else pos[id(S[i])]
        for i in range(len(S)):
            for j in range(i+1,len(S)):
                if where(i)>where(j) or (where(i)==where(j) and i>j):
                    if df[j]&(rd[i]|df[i]) or df[i]&rd[j] or (S[i][0] in ('o','e') and S[j][0] in ('o','e')) or (not pure[i] and not pure[j] and S[i][0] not in ('=','p') and S[j][0] not in ('=','p')): s.why='passes %s %s'%(str(S[i][:2])[:60],str(S[j][:2])[:60]); return None
        S[:]=out; s.index(); return inside
    def count(s,k,n=1): s.n[k]=s.n.get(k,0)+n
T=lambda n:('i','temp_%d'%n)
def cond_t(c): u=set(); temps(c,u); return u
temps_=cond_t
def plain(x): return all(y[0] in('=','p','if') and not (y[0]=='=' and effect(y[2])) for y in every([x]))
def weight(x):
    """about how many instructions a statement is"""
    c=[0]
    def f(e):
        if e[0]=='b' or e[0]=='t': c[0]+=1
        elif e[0]=='c': c[0]+=4 if e[1].startswith('texture') else 2 if e[1] in('sqrt','exp2') else 0 if e[1] in('vec2','vec3','vec4','abs','clamp') else 1
    for y in every([x]):
        for e in exprs(y): walk(e,f)
    return c[0]
c8=lambda i,ch: 'fp_c8.data[%d].%s'%(i,ch)
FLAG='support_buffer.render_scale[72]' # 0: the runtime saw nothing drawn into the sun's shadow map
AMOUNT=P_('fma(max(W_a, W_b), fp_c8.data[43].w, W_t * clamp(W_a + W_b, 0.0, 1.0))')
MIX=P_('fma(W_F, (-(W_X)) + W_G, W_X)')
DENS=P_('fma((-(exp2(log2(abs((-(clamp(W_e, 0.0, 1.0))) + 1.0)) * fp_c8.data[36].w))), fp_c8.data[36].z, fp_c8.data[36].z)')
TINT=[P_('fma(W_T, fma(W_X, fp_c8.data[135].%s, (-(W_X))), W_X)'%c) for c in 'xyz']
TAMT=P_('clamp(W_d * fp_c8.data[134].x, 0.0, 1.0) * W_r')
SPEC=[P_('fma(W_f, W_a, W_b) * W_s * fp_c8.data[60].%s'%c) for c in 'xyz']
GGX=P_('W_v * W_n * (1.0 / W_g) * (W_h * (W_n * (W_r * (1.0 / max(W_k * 3.14159274, 9.99999975E-05)))))')
SKYF=P_('clamp(W_z * (-(1.0 / fp_c8.data[27].w)), 0.0, 1.0)')
SKY=P_('fma(W_f, (-(W_s)) + W_g, W_s)')
POWR=P_('exp2(log2(abs(W_p)) * fp_c5.data[18].x)')
def flat(S): return S
def r_sun(o):
    """The sun's shadow map: read only while the runtime says that something was drawn into it."""
    if not o.shadow or 'render_scale' not in o.sh.head: return
    def level(S,after):
        V=[]
        for st in list(S):
            if st[0] not in ('=','p','o'): continue
            for e in exprs(st):
                hit=[]
                def f(x):
                    if x[0]=='c' and x[1].startswith('texture') and x[2][0]=='i' and x[2][1] in o.shadow: hit.append(x)
                walk(e,f)
                for h in hit: V.append(o.pull(S,st,h))
        for x in S:
            if x[0]=='if':
                rest=set(after)
                for y in S:
                    if y is not x: used([y],rest)
                level(x[2],rest|used([x],set())); level(x[3],rest)
        if V:
            if o.guard(S,V,P_(FLAG+' != 0.0'),{v:ONE for v in V},after) is not None: o.count('sun',len(V))
            else:
                for v in V:
                    if o.guard(S,[v],P_(FLAG+' != 0.0'),{v:ONE},after) is not None: o.count('sun')
                    else: o.count('sun failed')
    level(o.body,set())
def r_fog(o):
    S=o.body; R=[]
    for st in S:
        if st[0] not in ('=','o'): continue
        for (x,e,b) in o.find(MIX,[st]):
            f=o.fit(AMOUNT,b['W_F'])
            if f: R.append((st,e,b,f))
    if len(R)!=3:
        if R: o.count('fog %d'%len(R))
        return
    F=o.pull(S,R[0][0],R[0][2]['W_F']); G=[]
    for st,e,b,f in R:
        if b['W_F']!=T(F) : o.swap(st,b['W_F'],T(F))
        G.append(o.pull(S,st,b['W_G']))
    # the fog in the distance begins at a depth; the two layers by height are often off
    D=o.find(DENS); D=[d for d in D if d[0][0]=='=']
    if not D: o.count('fog without distance'); return
    We=D[0][2]['W_e']; ws=set(); temps(We,ws)
    if any(x not in o.one for x in ws): return
    high='%s != 0.0 || %s != 0.0'%(c8(38,'x'),c8(38,'z')); cond=('b','||',P_(high),('b','>',We,Z)); V=[F]+G
    inside=o.guard(S,V,cond,{v:Z for v in V})
    if inside is None: o.count('fog failed'); return
    o.count('fog'); node=next(x for x in S if x[0]=='if' and x[2] is inside)
    # with both layers off (the usual case) a shorter text for the same numbers
    ir.CONST.clear(); ir.CONST.update({cu(8,38,'x'):Z,cu(8,38,'z'):Z}); RANGE.clear(); import copy
    short=simplify(copy.deepcopy(inside),{},o.sh.ty); ir.CONST.clear(); NEAR1=P_('W_a * (1.0 / (W_a + 9.99999975E-06))')
    o2=Opt.__new__(Opt); o2.sh=o.sh; o2.body=short; o2.index(); o2.one={**o.one,**o2.one}
    for x in every(short):
        def f(e):
            if e[0] in 'ni': return e
            e=tuple(f(y) if isinstance(y,tuple) else y for y in e)
            if e[0]=='b' and e[1]=='*' and o2.fit(NEAR1,e) is not None: return ONE
            return e
        for i in range(1,len(x)):
            if isinstance(x[i],tuple): x[i]=f(x[i])
    RANGE.clear(); short=simplify(short,{},o.sh.ty)
    for x in every(short): # (a - b) + b, left over where a share became 1
        def g(e):
            if e[0] in 'ni': return e
            e=tuple(g(y) if isinstance(y,tuple) else y for y in e)
            if e[0]=='b' and e[1]=='+':
                for p,q in((e[2],e[3]),(e[3],e[2])):
                    if p[0]=='b' and p[1]=='+' and p[3]==('u','-',q): return p[2]
                    if p[0]=='b' and p[1]=='+' and p[2]==('u','-',q): return p[3]
                    if p[0]=='c' and p[1]=='fma' and p[4]==('u','-',q): return ('b','*',p[2],p[3])
            return e
        for i in range(1,len(x)):
            if isinstance(x[i],tuple): x[i]=g(x[i])
    short=dce(short,set(V));
    # the noise only counts where its own bias leaves room for it
    o2.body=short; o2.index(); keep=o2.one; N=[x for x in short if x[0]=='=' and x[2][0]=='f' and x[2][1][0]=='c' and x[2][1][1]=='texture' and any(re.search(r'uniform sampler3D %s;'%re.escape(y[1]),o.sh.head) for y in [x[2][1][2]])]
    for x in N:
        u=[e for (st,e,b) in o2.find(P_('clamp(temp_%d + W_c, 0.0, 1.0)'%x[1]),short)]; c=[e[2][3] if e[2][2]==T(x[1]) else e[2][2] for e in u]; k=sum(1 for st in short for e in exprs(st) for q in [0] if x[1] in cond_t(e))
        if u and len({repr(q) for q in c})==1 and c[0][0]=='f':
            if o2.guard(short,[x[1]],('b','<',c[0],ONE),{x[1]:Z},set(V)) is not None: o.count('noise')
    node[2]=[['if',P_('%s == 0.0 && %s == 0.0'%(c8(38,'x'),c8(38,'z'))),short,inside]]; o.index()
def r_tint(o):
    """The last colour change starts at a far distance (1,000 units in the jungle)."""
    S=o.body; O=[x for x in S if x[0]=='o' and re.fullmatch(r'out_attr0\.[xyz]',x[1])]
    if len(O)!=3: return
    X=[]
    for ch,x in zip('xyz',sorted(O,key=lambda x:x[1])):
        r=None; seen=set(); st=[x[2]]
        while st and r is None:
            e=st.pop(0)
            if e in seen: continue
            seen.add(e); f=o.fit(TINT['xyz'.index(ch)],e)
            if f: r=f; break
            e2=o.res(e)
            if e2 is not e: st.append(e2); continue
            if e[0] not in 'ni': st+=[y for y in e[1:] if isinstance(y,tuple)]
            if len(seen)>60: break
        if r is None: return
        X.append((x,r))
    A=[o.fit(TAMT,r['W_T']) for x,r in X]
    if None in A: return
    V=[o.pull(S,x,x[2]) for x,r in X]; d=A[0]['W_d']; els={v:r['W_X'] for v,(x,r) in zip(V,X)}
    # the output's own form must be the colour itself where the tint is 0: out = fma(T*w, luma - c, c)
    if o.guard(S,V,('b','>',('b','*',d,cu(8,134,'x')),Z),els) is not None: o.count('tint')
    else: o.count('tint failed')
CORE=[P_('W_n * (W_r * (1.0 / max(W_k * 3.14159274, 9.99999975E-05)))'),P_('W_n * (W_q * W_r * (1.0 / max(W_k * 3.14159274, 9.99999975E-05)))')]
def r_spec(o):
    """The sun's glint and its light: only where the surface faces the sun."""
    S=o.body; R=[]
    for c in CORE:
        R=o.find(c,[y for y in S if y[0]=='='])
        if R: break
    if len(R)!=1: o.count('spec %d'%len(R)) if R else None; return
    st,e,b=R[0]; n=b['W_n']
    if n[0]!='i':
        n=T(o.pull(S,st,n))
    d=o.res(n)
    if not(d[0]=='c' and (d[1]=='clamp' and isf(d[3],0) or d[1]=='max' and isf(d[2],0))): o.count('spec not clamped'); return
    q=[x for x in S if x[0]=='=' and T(x[1])==n]
    if len(q)!=1: o.count('spec set elsewhere'); return
    zero(o,{int(n[1][5:]):Z},('b','>',n,Z),10,'spec',skip=q[0])
def r_sky(o):
    """Beyond a distance the sky's picture has faded into a plain gradient: not read there."""
    S=o.body; V=[]; F=None
    for st in S:
        if st[0] not in ('=','o'): continue
        for x,e,b in o.find(SKY,[st]):
            f=o.fit(SKYF,b['W_f'])
            if not f: continue
            r=b['W_s']; k=0; q=o.res(r); W_=set(); st2=[q]
            while st2:
                z=st2.pop()
                z=o.res(z)
                if z[0]=='c' and z[1]=='textureLod': W_.add(z); continue
                if z[0] in 'ni': continue
                st2+=[y for y in z[1:] if isinstance(y,tuple)]
            for y in S:
                if y[0]=='=' and any(y[2]==('f',w,'xyz') or y[2]==w for w in W_): V.append(y[1])
            F=b['W_f']
    V=list(dict.fromkeys(V))
    if not V or F is None: return
    ty={v:o.sh.ty[v][1] for v in V}
    if any(t!='vec3' for t in ty.values()): return
    zero=('c','vec3',Z,Z,Z)
    if o.guard(S,V,('b','<',F,ONE),{v:zero for v in V}) is not None: o.count('sky',len(V)); return
    n=0
    for v in V:
        if o.guard(S,[v],('b','<',F,ONE),{v:zero}) is not None: n+=1
    o.count('sky' if n else 'sky failed',n or 1)
import copy
def zero(o,known,cond,least,rule,consts=None,skip=None,extra=None):
    """Leaves out what is multiplied by nothing. known: temps that are 0 (and consts: constants) when cond does not hold.
    Products with such a factor become 0; the other factor is only worked out where cond holds."""
    S=o.body; ir.CONST.clear(); ir.CONST.update(consts or {}); RANGE.clear(); env=dict(known); probe=copy.deepcopy([x for x in S if x is not skip]); simplify(probe,env,o.sh.ty); fe=env; V=[]
    def nul(e): return isf(sub(e,fe),0)
    marks=[]
    def go(e,st):
        if e[0] in 'ni': return
        if e[0]=='b' and e[1]=='*' and (nul(e[2]) or nul(e[3])): marks.append((st,e)); return
        if e[0]=='c' and e[1]=='fma' and (nul(e[2]) or nul(e[3])):
            marks.append((st,e)); go(e[4],st); return
        for x in e[1:]:
            if isinstance(x,tuple): go(x,st)
    for st in S:
        if st[0] in ('=','o') and st is not skip:
            for e in exprs(st): go(e,st)
    ir.CONST.clear(); RANGE.clear(); C=cond_t(cond)
    for st,e in marks:
        if st not in S and not any(x is st for x in S): continue
        if e[0]=='b':
            if ew(e)<1: continue
            if st[0]=='=' and st[1] in C: continue
            V.append(o.pull(S,st,e))
        else:
            for q in(2,3):
                x=e[q]
                if ew(x)>=1 and not(x[0]=='i'): V.append(o.pull(S,st,x))
                elif x[0]=='i' and x[1].startswith('temp_') and int(x[1][5:]) in o.one and int(x[1][5:]) not in C and int(x[1][5:]) not in known:
                    n=o.sh.new('float'); i=next(k for k,y in enumerate(S) if y is st); S.insert(i,['=',n,x]); r=T(n)
                    def f(z,old=e):
                        if z==old: l=list(old); l[q]=r; return tuple(l)
                        if z[0] in 'ni': return z
                        return tuple(f(y) if isinstance(y,tuple) else y for y in z)
                    ne=f(e); o.swap(st,e,ne); e=ne; o.one[n]=x; V.append(n)
    V=[v for v in dict.fromkeys(V) if v not in C]
    if not V: return
    r=o.guard(S,V,cond,{**{v:Z for v in V},**(extra or {})},least=least)
    if r is not None: o.count(rule); return r
    if not o.why: return
    # not all at once: what goes, starting with the largest
    n=0; one=[]
    for v in V:
        t=copy.copy(o); s0=list(S); q=o.guard(S,[v],cond,{v:Z},least=max(least,6))
        if q is not None: one.append((sum(weight(x) for x in q),v)); S[:]=s0; o.index()
    done=set()
    for w_,v in sorted(one,reverse=True):
        if v in done: continue
        g=[v]
        for w2,u in sorted(one,reverse=True): # together with others where that works
            if u!=v and u not in done:
                s0=list(S); q=o.guard(S,g+[u],cond,{x:Z for x in g+[u]},least=1)
                if q is not None: g.append(u); S[:]=s0; o.index()
        q=o.guard(S,g,cond,{x:Z for x in g},least=max(least,6))
        if q is not None: n+=1; done|=set(g)
    o.count(rule if n else rule+' failed: '+o.why[:40],n or 1)
def ew(e):
    c=[0]
    def f(x):
        if x[0] in 'bt': c[0]+=1
        elif x[0]=='c' and x[1] not in('abs','vec2','vec3','vec4'): c[0]+=1
    walk(e,f); return c[0]
def lampif(o):
    L=[x for x in o.body if x[0]=='if' and any(y[0]=='do' for y in every([x]))]
    if len(L)!=1: return None
    x=L[0]; a=any(y[0]=='do' for y in every(x[2])); b=any(y[0]=='do' for y in every(x[3]))
    if a==b: return None
    on,off=(x[2],x[3]) if a else (x[3],x[2]); z=[y[1] for y in off if y[0]=='=' and isf(y[2],0)]
    return x,(x[1] if a else neg(x[1])),z
def r_power(o):
    """The lamps' light in the last sum: nothing to work out where no lamp was."""
    l=lampif(o)
    if l: zero(o,{t:Z for t in l[2]},l[1],0,'power',skip=l[0])
OFF=[(30,'xyz'),(15,'xyz'),(14,'xyz'),(19,'x'),(12,'xyz'),(13,'xyz'),(20,'xyz'),(21,'xy'),(38,'xyz'),(39,'xyz'),(44,'xyz')] # colours of a material that are often black
def r_off(o):
    """Layers of a material (glow, tint, wetness ..) that its own constants switch off."""
    C=constants(o.body)
    for i,ch in OFF:
        have=[c for c in ch if('fp_c5',i,c) in C]
        if not have: continue
        k={cu(5,i,c):Z for c in have}; c=None
        for x in have: t=('b','!=',cu(5,i,x),Z); c=t if c is None else ('b','||',c,t)
        zero(o,{},c,14,'off %d'%i,consts=k)
def rows(o,r,ch):
    """every c6[..+r].ch the shader reads (the ground's table of materials)"""
    R=set()
    def f(e):
        if e[0]=='f' and e[2]==ch and e[1][0]=='x' and e[1][1]==('f',('i','fp_c6'),'data') and e[1][2][0]=='b' and e[1][2][1]=='+' and num(e[1][2][3])==('i',r): R.add(e)
    for x in every(o.body):
        for e in exprs(x): walk(e,f)
    return R
def r_rim(o):
    """The ground's light along the edges: most of its materials have none."""
    R=rows(o,4,'w')
    if len(R)!=2: return
    R=sorted(R,key=repr); zero(o,{},('b','!=',('c','max',R[0],R[1]),Z),20,'rim',consts={x:Z for x in R})
def r_glow(o):
    R={ch:rows(o,5,ch) for ch in 'xyz'}
    if any(len(v)!=2 for v in R.values()): return
    tm=[x for x in every(o.body) if x[0]=='=' and x[2][0]=='b' and x[2][1]=='*' and num(x[2][3])==('i',176)]
    k={}; idx=set()
    for v in R.values():
        for x in v: k[x]=Z
def r_rough(o):
    """A dull surface that is no metal: the sun's glint and the mirror image are too faint to see."""
    S=o.body; f=[b for st,e,b in o.find(P_('fma(W_r, 0.840000033, 0.159999996)'),[x for x in S if x[0]=='='])]; g=[b for st,e,b in o.find(P_('fma(W_m, W_a + (-0.0399999991), 0.0399999991)'),[x for x in S if x[0]=='='])]
    if not f or not g: o.count('rough no'); return
    r,m=f[0]['W_r'],g[0]['W_m']
    if r[0]!='i' or m[0]!='i': o.count('rough no names'); return
    c=('b','||',('b','<',r,('n','0.85')),('b','>',m,('n','0.1'))); o.dull=c
def outside(S,B,u):
    """temps read anywhere but in the block B"""
    for x in S:
        if x[0]=='if':
            temps(x[1],u)
            for y in(x[2],x[3]):
                if y is not B: outside(y,B,u)
        elif x[0]=='do':
            temps(x[2],u)
            if x[1] is not B: outside(x[1],B,u)
        else: used([x],u)
    return u
def carried(B):
    """temps read in B before they are set there (they come from the round before)"""
    d=set(); r=set()
    for x in B: r|=used([x],set())-d; d|=defs([x],set())
    return r
NEARL=P_('clamp(inversesqrt(W_d) * W_size, 0.0, 1.0)')
def r_lamps(o):
    """A lamp that does not reach the pixel is left at once."""
    for S in blocks(o.body):
        for d in [x for x in S if x[0]=='do']:
            B=d[1]; acc=[]; prev={}
            for x in B: # sums: tN = fma(a, b, tP) with tP a copy of the running value
                if x[0]=='=' and x[2][0]=='c' and x[2][1]=='fma' and x[2][4][0]=='i':
                    p=x[2][4]; q=[y for y in B if y[0]=='=' and T(y[1])==p]
                    if q and q[0][2][0]=='i' and any(z[0]=='=' and z[1]==int(q[0][2][1][5:]) and z[2]==T(x[1]) for z in B): acc.append(x); prev[x[1]]=p
            if len(acc) not in(3,6):
                o.count('lamp loop other'); continue
            V=[x[1] for x in acc]; o.index(); far=outside(o.body,B,set())|carried(B)|set(V)
            # inside the loop temps are set once per round, which is what the patterns need
            cond=None; kind=None
            t=[(x,e,b) for x,e,b in o.find(NEARL,B) if x[0]=='=']
            if len(acc)==6 and t:
                # the first of them: size over distance; the radius is the constant that squares with the distance
                for x,e,b in t:
                    dd=o.res(b['W_d']); d2=b['W_d']
                    for y,e2,b2 in o.find(P_('clamp(fma((-(sqrt(W_q))), W_r, 1.0), 0.0, 1.0)'),B):
                        r=b2['W_r']
                        cond=(d2,b['W_size'],r); break
                    if cond: break
                if cond:
                    d2,size,r=cond; a=('b','<',('b','*',('b','+',('c','sqrt',d2),('u','-',('b','+',size,('n','0.01')))),('c','abs',r)),ONE); kind='lamp'
                    if o.guard(B,V,a,prev,far) is not None: o.count(kind)
                    else: o.count(kind+' failed'); print(o.why)
                else: o.count('lamp other')
            elif len(acc)==6:
                f=[(x,e,b) for x,e,b in o.find(P_('(abs(W_a) < W_b) ? 1.0 : 0.0'),B) if x[0]=='=' and x[2]==e]
                if len(f)==1 and o.guard(B,V,('b','<',('c','abs',f[0][2]['W_a']),f[0][2]['W_b']),prev,far) is not None: o.count('sheet lamp')
                else: o.count('sheet lamp failed')
            else:
                f=[(x,e,b) for x,e,b in o.find(P_('((abs(W_a) < W_b && abs(W_c) < W_d) ? 1.0 : 0.0) * ((abs(W_e) < W_f) ? 1.0 : 0.0)'),B)]
                if len(f)==1:
                    b=f[0][2]; c=('b','&&',('b','&&',('b','<',('c','abs',b['W_a']),b['W_b']),('b','<',('c','abs',b['W_c']),b['W_d'])),('b','<',('c','abs',b['W_e']),b['W_f']))
                    if o.guard(B,V,c,prev,far) is not None: o.count('volume lamp')
                    else: o.count('volume lamp failed')
                else: o.count('volume lamp other')
def blocks(S):
    yield S
    for x in S:
        if x[0]=='if': yield from blocks(x[2]); yield from blocks(x[3])
        elif x[0]=='do': yield from blocks(x[1])
IDX=P_('uint(((((W_i + ((W_i >> 31) & 3)) >> 2) << 4) + (12 & (W_i << 2))) + W_c) >> 2')
IDX2=P_('uint(((int(trunc(float(uint(W_i)) * 0.25)) << 4) + (12 & (W_i << 2))) + W_c) >> 2')
LAY=P_('clamp(uint(max(roundEven(float(W_v)), 0.0)), 0u, 0xFFFFu)')
def nonneg(o,e,d=0):
    """an int that can't be below 0"""
    e=o.res(e); v=num(e)
    if v: return v[1]>=0
    if d>12: return False
    if e[0]=='b' and e[1] in '+*': return nonneg(o,e[2],d+1) and nonneg(o,e[3],d+1)
    if e[0]=='b' and e[1]=='<<': return nonneg(o,e[2],d+1)
    if e[0]=='b' and e[1]=='&': return nonneg(o,e[2],d+1) or nonneg(o,e[3],d+1)
    if e[0]=='c' and e[1]=='int':
        x=o.res(e[2])
        if x[0]=='c' and x[1]=='trunc': x=o.res(x[2])
        r=low(o,x); return r is not None and r>=0
    return False
def low(o,x,d=0):
    """a float's lowest value, if known"""
    x=o.res(x); v=num(x)
    if v: return v[1]
    if d>8: return None
    if x[0]=='c' and x[1]=='clamp': return low(o,x[3],d+1)
    if x[0]=='c' and x[1]=='max':
        r=[q for q in(low(o,x[2],d+1),low(o,x[3],d+1)) if q is not None]; return max(r) if r else None
    if x[0]=='c' and x[1]=='min':
        a,b=low(o,x[2],d+1),low(o,x[3],d+1); return min(a,b) if a is not None and b is not None else None
    if x[0]=='b' and x[1]=='*':
        a,b=low(o,x[2],d+1),low(o,x[3],d+1); return a*b if a is not None and b is not None and a>=0 and b>=0 else None
    if x[0]=='c' and x[1] in('abs','float'): return 0.0 if x[1]=='abs' else None
    return None
def r_idx(o,tiles=False):
    """Word numbers in the constants: the translator's long way round for i * 4 + base."""
    n=0
    for x in every(o.body):
        for p in(IDX,IDX2):
            for e in exprs(x):
                hit=[]
                def f(y):
                    if y[0]=='b' and y[1]=='>>':
                        b=o.fit(p,y)
                        if b and num(b['W_c']) and num(b['W_c'])[1]%4==0 and (num(b['W_c'])[1]==0x3040 if tiles else (p is IDX2 or num(b['W_c'])[1]==0x3040 or nonneg(o,b['W_i']))): hit.append((y,b))
                walk(e,f)
                for y,b in hit: o.swap(x,y,('c','uint',('b','+',b['W_i'],mk('i',num(b['W_c'])[1]//4)))); n+=1
    if tiles: o.index(); return
    for x in every(o.body): # an array's layer from a whole number
        for e in exprs(x):
            hit=[]
            def f(y):
                if y[0]=='c' and y[1]=='clamp':
                    b=o.fit(LAY,y)
                    if b:
                        v=o.res(b['W_v'])
                        if v[0]=='c' and v[1] in('int','floatBitsToInt') or o.sh.ty.get(int(b['W_v'][1][5:]) if b['W_v'][0]=='i' and b['W_v'][1].startswith('temp_') else -1,('',''))[1]=='int': hit.append((y,b['W_v']))
            walk(e,f)
            for y,v in hit: o.swap(x,y,('c','uint',('c','clamp',v,('n','0'),('n','65535')))); n+=1
    if n: o.count('idx',n); o.index()
PROBE=P_('textureLod(W_s, vec4(W_x, W_y, W_z, float(int(W_l))), W_m)')
def r_probe(o):
    """Two reflection probes: the second only where it is another one."""
    S=o.body; R=[]
    cubes=set(re.findall(r'uniform samplerCubeArray (\w+);',o.sh.head))
    for x in S:
        if x[0]=='=' and x[2][0]=='f' and x[2][1][0]=='c' and x[2][1][1]=='textureLod' and x[2][1][2][0]=='i' and x[2][1][2][1] in cubes:
            b=o.fit(PROBE,x[2][1])
            if b: R.append((x,b))
    V=[]; els={}; c=None
    for i,(x,b) in enumerate(R):
        for y,b2 in R[:i]:
            if y[1] not in els and x[2][2]==y[2][2] and all(o.same(b[q],b2[q]) for q in('W_x','W_y','W_z','W_m')) and b['W_l']!=b2['W_l']:
                k=(b2['W_l'],b['W_l'])
                if c is None: c=k
                if k==c: V.append(x[1]); els[x[1]]=T(y[1])
                break
    if not V: return
    # the values are read through copies of their parts
    if o.guard(S,V,('b','!=',c[0],c[1]),els) is not None: o.count('probe',len(V)); return
    n=0
    for v in V:
        if o.guard(S,[v],('b','!=',c[0],c[1]),{v:els[v]}) is not None: n+=1
    o.count('probe' if n else 'probe failed: '+o.why[:40],n or 1)
VOTE='allInvocationsARB'; REF=False
SHARE=('1.25','0.125'); NEAR=None # NEAR: a direction counts where it comes within this of the strongest (else: from a fifth on)
def r_mats(o):
    """The ground's second material: where its share shows (0.1 to 0.9, stretched so that nothing jumps); beyond, the stronger one alone."""
    S=o.body; N=[x for x in S if x[0]=='=' and x[2][0]=='b' and x[2][1]=='!=' and x[2][2][0]=='i' and x[2][3][0]=='i']
    f=[(st,b) for st,e,b in o.find(P_('exp2(log2(abs(W_l * W_s)) * 3.25)'))]+[(st,b) for st,e,b in o.find(P_('exp2(log2(abs(W_s * W_l)) * 3.25)'))]
    sh_={b[q] for st,b in f for q in('W_s','W_l') if b[q][0]=='i' and b[q][1].startswith('temp_')}
    half={x[2][2] for x in every(S) if x[0]=='=' and x[2][0]=='b' and x[2][1]=='>=' and x[2][3]==('n','0.5')}
    N=[x for x in N if o.sh.ty.get(int(x[2][2][1][5:]),('',''))[1]=='int' and o.sh.ty.get(int(x[2][3][1][5:]),('',''))[1]=='int']
    c=(sh_&half) or half
    if len(N)!=1 or len(c)!=1: o.count('mats no %d %d'%(len(N),len(c))) if N and sh_ else None; return
    s=next(iter(c)); a,b=N[0][2][2],N[0][2][3]; ids=[int(q[1][5:]) for q in(a,b,s)]; at=[]
    for q in ids:
        d=[i for i,x in enumerate(S) if q in defs([x],set())]
        if len(d)!=1 or S[d[0]][0]!='=': o.count('mats set more than once'); return
        at.append(d[0])
    i=max(at)
    if any(set(ids)&used([x],set()) for x in S[min(at)+1:i+1] if x[0]!='=' or x[1] not in ids): o.count('mats read before'); return
    n1,n2,ns=o.sh.new('int'),o.sh.new('int'),o.sh.new('float'); rest=S[i+1:]; vt=(lambda e:e) if REF else (lambda e:('c',VOTE,e)); m={a:T(n1),b:T(n2),s:T(ns)}
    ren(rest,m); S[i+1:]=[['=',ns,('c','clamp',('c','fma',s,('n',SHARE[0]),('u','-',('n',SHARE[1]))),Z,ONE)],['=',n1,('t',vt(('b','>=',T(ns),ONE)),b,a)],['=',n2,('t',vt(('b','<=',T(ns),Z)),a,b)]]+rest; o.index(); o.count('mats')
def ren(S,m):
    def f(e):
        r=m.get(e)
        if r is not None: return r
        if e[0] in 'ni': return e
        return tuple(f(x) if isinstance(x,tuple) else x for x in e)
    for x in every(S):
        for i in range(1,len(x)):
            if isinstance(x[i],tuple): x[i]=f(x[i])
def r_over(o):
    """The ground's cover layer (moss, snow ..): its textures only where the vertices ask for it."""
    M=o.find(P_('clamp(fma(W_p, -1.20000005, 1.08000004), 0.0, 1.0)')); P=[b['W_p'] for st,e,b in M]; P=[o.res(p) for p in P]
    if not P or any(p!=P[0] for p in P) or not(P[0][0]=='f' and P[0][1][0]=='i' and P[0][1][1].startswith('in_attr')): return
    n=0
    for x in every(o.body):
        if x[0]=='=' and x[2][0]=='b' and x[2][1]=='>' and num(x[2][3])==('i',-1): x[2]=('b','&&',x[2],('b','<',('c','fma',P[0],('u','-',('n','1.20000005')),('n','1.08000004')),ONE)); n+=1
    if n: o.count('over',n); o.index()
VOTE='allInvocationsARB'
def base(c):
    """a condition without its nots: (expression, true or turned round)"""
    r=True
    while c[0]=='u' and c[1]=='!': c=c[2]; r=not r
    return c,r
def join(S,live,ty,limit=260,depth=0):
    """Several ifs with the same condition become one, with what stands between them on both sides: each side then only keeps what it needs."""
    i=0
    while i<len(S):
        x=S[i]
        if x[0]!='if' or any(y[0]=='do' for y in every([x])): i+=1; continue
        c,r=base(x[1]); T_=cond_t(c); J=None; w=0
        if c[0]=='c' and c[1]==VOTE: i+=1; continue
        for j in range(i+1,len(S)):
            y=S[j]
            if y[0]=='do' or any(z[0]=='do' for z in every([y])) or any(z[0] in('o','e') or z[0]=='=' and effect(z[2]) for z in every([y])): break
            if y[0]=='if' and base(y[1])[0]==c: J=j; J_w=w
            else: w+=weight(y)+(1 if y[0]!='=' else 0)
            if w>limit or defs([y],set())&T_: break
        if J is None or defs([x],set())&T_: i+=1; continue
        sides=[]
        for val in(True,False):
            B=[]
            for k in range(i,J+1):
                y=S[k]
                if y[0]=='if' and base(y[1])[0]==c: B+=copy.deepcopy(y[2] if base(y[1])[1]==val else y[3])
                else: B.append(copy.deepcopy(y))
            ren(B,{c:('i','true' if val else 'false')}); sides.append(B)
        S[i:J+1]=[['if',c,sides[0],sides[1]]]
    for k,x in enumerate(S):
        if x[0]=='if':
            for b in(2,3): join(x[b],None,ty,limit,depth+1)
        elif x[0]=='do': join(x[1],None,ty,limit,depth+1)
    return S
def tidy(o):
    """known values put in, dead ones dropped, copies of copies seen through"""
    ir.CONST.clear(); RANGE.clear(); o.body[:]=dce(simplify(o.body,{},o.sh.ty),set()); o.index()
def push(S,ty,sh,ext=frozenset(),top=None):
    """What only one side of an if reads moves into it (into both sides of a vote: only one of them ever runs)."""
    top=S if top is None else top; i=len(S)-1
    while i>=0:
        x=S[i]
        if x[0]=='=' and x[1] not in ext and not effect(x[2]) and x[2][0]!='n':
            n=x[1]; J=[j for j in range(i+1,len(S)) if n in used([S[j]],set())]
            if len(J)==1 and S[J[0]][0]=='if' and n not in cond_t(S[J[0]][1]) and not any(n in defs([y],set()) for k,y in enumerate(S) if k!=i):
                j=J[0]; y=S[j]; r=used([x],set()); vote=y[1][0]=='c' and y[1][1]==VOTE; a,b=n in used(y[2],set()),n in used(y[3],set()); tex=has(x[2],'texture(') 
                if not any(defs([S[k]],set())&r for k in range(i+1,j)) and not any(z[0]=='do' for z in every([y])) and n not in defs([y],set()) and not r&defs([y],set()):
                    light=x[2][0]=='i' or x[2][0]=='f' and x[2][1][0]=='i'
                    if (vote or light or a!=b) and not(tex and not vote):
                        ok=vote or light or not coord(sh,y,n)
                        if ok:
                            if a: y[2].insert(0,copy.deepcopy(x))
                            if b: y[3].insert(0,copy.deepcopy(x))
                            del S[i]
        i-=1
    for x in S:
        if x[0]=='if':
            for b in(x[2],x[3]):
                if b: push(b,ty,sh,outside(top,b,set()),top)
        elif x[0]=='do': push(x[1],ty,sh,outside(top,x[1],set())|carried(x[1]),top)
def has(e,w):
    r=[0]
    def f(y):
        if y[0]=='c' and (y[1]+'(').startswith(w): r[0]=1
    walk(e,f); return r[0]
def coord(sh,y,n):
    """does a lookup with the mip level taken from its neighbours hang on temp n inside y"""
    t={n}; ch=True
    while ch:
        ch=False
        for z in every([y]):
            if z[0] in('=','p') and z[1] not in t and used([z],set())&t: t.add(z[1]); ch=True
    for z in every([y]):
        for e in exprs(z):
            if has(e,'texture(') and cond_t(e)&t:
                hit=[0]
                def f(q):
                    if q[0]=='c' and q[1]=='texture' and cond_t(q)&t: hit[0]=1
                walk(e,f)
                if hit[0]: return True
    return False
def r_push(o):
    k=len(o.body); push(o.body,o.sh.ty,o.sh); o.index()
    if len(o.body)!=k: o.count('push',k-len(o.body))
def r_join(o):
    n=sum(1 for x in every(o.body) if x[0]=='if'); w=sum(weight(x) for x in o.body); s0=copy.deepcopy(o.body); join(o.body,None,o.sh.ty); tidy(o); m=sum(1 for x in every(o.body) if x[0]=='if')
    if sum(1 for x in every(o.body))>3*sum(1 for x in every(s0)): o.body[:]=s0; o.count('join too long'); o.index(); return
    if m!=n: o.count('join')
def r_planes(o):
    """The ground is read from three directions. Those under a fifth are not (their share fades out before); a group of pixels that
    all need just one takes a text of its own, made from the long one with that direction's share as 1 and the others as 0."""
    S=o.body; R=[]
    for i,x in enumerate(S):
        if x[0]=='=':
            b=o.fit(P_('1.0 / (W_a + (W_b + W_c))'),x[2]) if x[2][0]=='b' and x[2][1]=='/' else None
            if b and all(b[q][0]=='i' for q in b): R.append((i,x[1],[b['W_a'],b['W_b'],b['W_c']]))
    if len(R)!=1: return
    i,n,A=R[0]; W=[]
    for a in A:
        w=[(j,x) for j,x in enumerate(S) if j>i and x[0]=='=' and x[2] in(('b','*',a,T(n)),('b','*',T(n),a))]
        if len(w)!=1: return
        W.append(w[0])
    ws=[x[1] for j,x in W]; last=max(j for j,x in W); first=min([j for j,x in enumerate(S) if set(ws)&used([x],set())]); end=max(j for j,x in enumerate(S) if set(ws)&used([x],set()))
    if first<=last:
        # weights used between: only plain statements, which may move down
        pass
    arr=set(re.findall(r'uniform sampler2DArray (\w+);',o.sh.head))
    def tx(x): return x[0]=='=' and bool(o.find(P_('texture(W_s, vec3(W_u, W_v, W_l))'),[x])) and any(e[2][1] in arr for st,e,b in o.find(P_('texture(W_s, vec3(W_u, W_v, W_l))'),[x]))
    # what is worked out from the textures before the weights are known goes down to the first use of a weight
    mv=set(); own=set()
    for j in range(last+1):
        x=S[j]
        if x[0]=='=' and (tx(x) or (used([x],set())&own)): mv.add(j); own.add(x[1])
        elif x[0]!='=' and (used([x],set())|defs([x],set()))&own: o.count('planes read early'); return
        elif x[0]=='=' and x[1] in own: return
    if any(S[j][1] in ws or S[j][1]==n for j in mv): return
    mvs=[S[j] for j in sorted(mv)]; mdef={t for x in mvs for t in defs([x],set())}; mread=used(mvs,set())
    if any(defs([S[j]],set())&mread-mdef for j in range(min(mv,default=last),last+1) if j not in mv and any(k<j for k in mv)) : # an input set again behind it
        pass
    head=[S[j] for j in range(last+1) if j not in mv]
    # inputs of the moved ones must be set once
    cnt={}
    for x in every(S):
        if x[0] in('=','p'): cnt[x[1]]=cnt.get(x[1],0)+1
    if any(cnt.get(t,0)>1 for t in mread-mdef): o.count('planes inputs set twice'); return
    conds={base(x[1])[0] for x in S[last+1:end+1] if x[0]=='if' and not any(y[0]=='do' for y in every([x]))}
    for j in range(end+1,min(len(S),end+90)):
        if S[j][0] in('o','e') or any(y[0]=='do' for y in every([S[j]])): break
        if S[j][0]=='if' and base(S[j][1])[0] in conds and not any(cond_t(base(S[j][1])[0])&defs([y],set()) for y in S[last+1:j]): end=j
    mid=mvs+S[last+1:end+1]; tail=S[end+1:]
    if any(y[0] in('o','e','do') or (y[0]=='=' and effect(y[2])) for y in every(mid)): o.count('planes not plain'); return
    a,b,c=(T(t) for t in ws); fifth=('n','0.200000003'); lt=lambda t:('b','<',t,fifth); pre=[]
    if NEAR: fifth=T(o.sh.new('float')); pre=[['=',int(fifth[1][5:]),('b','+',('c','max',a,('c','max',b,c)),('u','-',('n',NEAR)))]]
    p=[o.sh.new('bool') for _ in range(3)]
    sel=[['=',p[0],('b','&&',lt(b),lt(c))],['=',p[1],('b','&&',lt(a),lt(c))],['=',p[2],('b','&&',lt(a),lt(b))]]
    full=copy.deepcopy(mid); q=[o.sh.new('float') for _ in range(4)]; g=[o.sh.new('float') for _ in range(3)]
    fix=[['=',q[k],('c','max',('b','+',T(ws[k]),('u','-',fifth)),Z)] for k in range(3)]+[['=',q[3],('b','/',ONE,('b','+',T(q[0]),('b','+',T(q[1]),T(q[2]))))]]+[['=',g[k],('b','*',T(q[k]),T(q[3]))] for k in range(3)]
    ren(full,{T(ws[k]):T(g[k]) for k in range(3)}); node=fix+full; live=used(tail,set())
    for k in(() if REF else (2,1,0)):
        RANGE.clear(); ir.CONST.clear(); one=simplify(copy.deepcopy(mid),{ws[j]:ONE if j==k else Z for j in range(3)},o.sh.ty); one=dce(one,set(live)); node=[['if',('c',VOTE,T(p[k])),one,node]]
    if any(set(ws)&used([x],set()) for x in tail): return
    S[:]=head+pre+sel+node+tail; o.index(); o.count('planes')
SIZE=dict(vec2=2,vec3=3,vec4=4,ivec2=2,ivec3=3,ivec4=4,uvec2=2,uvec3=3,uvec4=4)
def mincut(E,s,t):
    """E {(a,b): room}; the nodes still reached from s once the flow to t is as large as it gets"""
    adj={}; r=dict(E)
    for a,b in E: r.setdefault((b,a),0); adj.setdefault(a,set()).add(b); adj.setdefault(b,set()).add(a)
    while True:
        seen={s:None}; q=[s]
        for a in q:
            for b in adj.get(a,()):
                if b not in seen and r[a,b]>0: seen[b]=a; q.append(b)
            if t in seen: break
        if t not in seen: return set(seen)
        path=[]; b=t
        while seen[b] is not None: path.append((seen[b],b)); b=seen[b]
        f=min(r[e] for e in path)
        for a,b in path: r[a,b]-=f; r[b,a]+=f
def r_behind(o):
    """What only matters behind the lamps' loops is worked out there, where that leaves fewer values waiting through them: the loops hold
    the most registers of all, and those decide how many groups of pixels the GPU keeps going, lamps or not."""
    S=o.body; at=[i for i,x in enumerate(S) if any(y[0]=='do' for y in every([x]))]
    if not at: return
    A,Z_=at[0],at[-1]; mid=S[A:Z_+1]; after=S[Z_+1:]; pre=S[:A]; ty=o.sh.ty; size=lambda v:SIZE.get(ty.get(v,('','float'))[1],1)
    cnt={}
    for x in every(S):
        if x[0] in('=','p'): cnt.setdefault(x[1],0); cnt[x[1]]+=1
    um,dm=used(mid,set()),defs(mid,set()); ua=used(after,set())
    U=[used([x],set()) for x in pre]; F=[defs([x],set()) for x in pre]; loc=[]
    for x in pre:
        c={}
        for y in every([x]):
            if y[0] in('=','p'): c[y[1]]=c.get(y[1],0)+1
        loc.append(c)
    tex=lambda x:any(('c' in(e[0],) and e[1].startswith('texture')) for y in every([x]) for e in parts(y))
    # may move: plain, no texture, its temps set nowhere else, its inputs not set again behind it
    can=set(); last={}
    for i,f in enumerate(F):
        for v in f: last[v]=i
    for i in range(len(pre)-1,-1,-1):
        x=pre[i]
        if x[0] not in('=','if') or not plain(x) or tex(x) or any(loc[i][v]!=cnt[v] for v in F[i]) or F[i]&(um|dm): continue
        if any(v in dm or last.get(v,-1)>i for v in U[i]-F[i]): continue
        if any(F[i]&U[j] and j not in can for j in range(i+1,len(pre))): continue # someone who stays reads it
        can.add(i)
    if not can: return
    INF=10**6; E={}; def_={v:i for i,f in enumerate(F) for v in f}
    for i in can:
        for v in F[i]:
            us=[j for j in can if j!=i and v in U[j]]
            for j in us: E[i,j]=INF
            if v in ua: E['s',i]=E.get(('s',i),0)+size(v)
            elif us:
                for j in us: E[j,('v',v)]=INF
                E[('v',v),i]=E.get((('v',v),i),0)+size(v)
    for v,d in def_.items():
        if d in can or v in um or v in ua: continue
        us=[j for j in can if v in U[j]]
        for j in us: E[j,('v',v)]=INF
        if us: E[('v',v),'t']=size(v)
    if not any(a=='s' for a,b in E): return
    M=sorted(i for i in mincut(E,'s','t') if isinstance(i,int)) if any(b=='t' for a,b in E) else sorted(can)
    if not M: return
    m=set(M)
    def wait(moved):
        """values that wait through the loops"""
        need=set(um)|set(ua)
        for i in moved: need|=U[i]
        return sum(size(v) for v,d in def_.items() if d not in moved and v in need)
    a,b=wait(set()),wait(m)
    if b>=a: return
    S[:]=[x for i,x in enumerate(pre) if i not in m]+mid+[pre[i] for i in M]+after; o.index(); o.count('behind',a-b)
def parts(y):
    """every expression in a statement (without the statements inside it)"""
    out=[]
    def f(e):
        if isinstance(e,tuple) and e and isinstance(e[0],str): out.append(e)
    for z in y[1:]:
        if isinstance(z,tuple): walk(z,f)
    return out
RULES=dict(behind=r_behind,push=r_push,join=r_join,idx=r_idx,probe=r_probe,over=r_over,planes=r_planes,mats=r_mats,off=r_off,rim=r_rim,sun=r_sun,fog=r_fog,tint=r_tint,spec=r_spec,sky=r_sky,power=r_power,lamps=r_lamps)
ORDER=('idx','mats','tint','fog','spec','sky','probe','power','off','rim','sun','lamps','over','planes','join','push','behind')
def glints(o):
    """The lamps' own glints (dropped at half detail since run 37)."""
    n=0
    for x in every(o.body):
        if x[0]=='=' and x[2][0]=='c' and x[2][1]=='abs':
            hit=[0]
            def f(e):
                if e==('n','0.000500000024'): hit[0]=1
            walk(x[2],f)
            if hit[0]: x[2]=Z; n+=1
    if n: tidy(o)
    return n
def reads(e): 
    u=set(); temps(e,u); return u
def flow(S,d,bad,path=''):
    for i,x in enumerate(S):
        k=x[0]
        if k=='if':
            for t in reads(x[1])-d: bad.setdefault(t,path+'/%d if cond'%i)
            a=set(d); b=set(d); a=flow(x[2],a,bad,path+'/%d+'%i); b=flow(x[3],b,bad,path+'/%d-'%i)
            d|= b if a is None else a if b is None else (a&b)
        elif k=='do':
            d2=flow(x[1],set(d),bad,path+'/%d do'%i)
            if d2 is not None:
                for t in reads(x[2])-d2: bad.setdefault(t,path+'/%d while'%i)
                d|=d2
        else:
            r=used([x],set())
            for t in r-d: bad.setdefault(t,path+'/%d %s'%(i,k))
            d|=defs([x],set())
            if k in('break','continue','return','discard'): return None
    return d
def pull(S,i,t):
    """what sets t goes in front of statement i; False: it cannot"""
    df=[defs([x],set()) for x in S]; M=set(); st=[t]
    while st:
        t=st.pop(); at=[j for j in range(len(S)) if t in df[j]]
        if not at or at[-1]<i: continue
        if len(at)!=1 or at[0]<=i: return False
        j=at[0]
        if j in M: continue
        x=S[j]
        if not(x[0]=='=' and not effect(x[2]) or x[0]=='if' and plain(x)) or any(sum(u in d for d in df)!=1 for u in df[j]): return False
        M.add(j); st+=list(used([x],set()))
    up=[S[j] for j in sorted(M)]
    if df[i]&set().union(*[used([x],set()) for x in up]): return False
    S[:]=S[:i]+up+[x for j,x in enumerate(S) if j>=i and j not in M]; return len(up)
def hoist(S):
    """for one block; returns how many tests"""
    n=0; i=0
    for x in S:
        if x[0]=='if': n+=hoist(x[2])+hoist(x[3])
        elif x[0]=='do': n+=hoist(x[1])
    while i<len(S):
        if S[i][0] in('if','do'):
            no=set()
            while 1:
                before=set().union(*[defs([x],set()) for x in S[:i]]) if i else set(); bad={}; flow([S[i]],set(before),bad); later=set().union(*[defs([x],set()) for x in S[i+1:]]) if i+1<len(S) else set()
                want=[t for t in bad if t in later and t not in no]
                if not want: break
                m=pull(S,i,want[0])
                if m is False: no.add(want[0])
                else: i+=m; n+=1
        i+=1
    return n
def fin(o):
    hoist(o.body) # guard may put a test in front of what sets its temps
    o.sh.body=o.body=dce(o.body,set()); x=o.sh.text()
    if VOTE+'(' in x and 'GL_ARB_shader_group_vote' not in x: i=x.index('\n',x.index('#version'))+1; x=x[:i]+'#extension GL_ARB_shader_group_vote : enable\n'+x[i:]
    return x
def opt(t,rules=ORDER,ref=False,both=False):
    """ref: only the shortcuts that change the picture a little (the ground's), without the branches: what the full text must equal.
    both: (text for whole detail, text for half detail, counts)"""
    global REF
    o=Opt(t); REF=ref
    if ref: rules=tuple(r for r in rules if r in('mats','planes')); r_idx(o,True) # a tile's number is never negative
    for r in ORDER:
        if r in rules: RULES[r](o); o.index()
    if not both: return fin(o),o.n
    w=fin(o); g=glints(o); o.n['glints']=g; return w,fin(o) if g else w,o.n
