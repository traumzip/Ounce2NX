"""The translated shaders as a small tree: parse, print, fold what is known, drop what nobody reads.
Expressions are tuples: ('n',text) number, ('i',name), ('c',name,args..) call, ('u',op,a), ('b',op,a,b), ('t',cond,a,b), ('x',a,index), ('f',a,field).
Statements: ['=',temp,expr] ['p',temp,field,expr] (one part of a vector) ['o',lhs text,expr] (output) ['if',cond,[..],[..]] ['do',[..],cond] ['e',text line] (discard, return ..)."""
import re,sys,math,struct
TOK=re.compile(r'\s*(?:(0x[0-9A-Fa-f]+u?|\d+\.\d*(?:[eE][+-]?\d+)?|\d+[eE][+-]?\d+|\d+u?)|([A-Za-z_]\w*)|(<<|>>|<=|>=|==|!=|&&|\|\||\^\^|[-+*/%<>&|^!~?:().,\[\]]))')
PREC={'||':1,'^^':2,'&&':3,'|':4,'^':5,'&':6,'==':7,'!=':7,'<':8,'>':8,'<=':8,'>=':8,'<<':9,'>>':9,'+':10,'-':10,'*':11,'/':11,'%':11}
class P:
    def __init__(s,t):
        s.k=[]; i=0; t=t.rstrip()
        while i<len(t):
            m=TOK.match(t,i); assert m,t[i:i+40]; s.k.append((0,m[1]) if m[1] else (1,m[2]) if m[2] else (2,m[3])); i=m.end()
        s.i=0
    def pk(s): return s.k[s.i] if s.i<len(s.k) else (3,'')
    def eat(s,x): assert s.pk()[1]==x,(x,s.k[s.i:s.i+6]); s.i+=1
    def expr(s):
        a=s.bin(1)
        if s.pk()==(2,'?'): s.i+=1; b=s.expr(); s.eat(':'); return ('t',a,b,s.expr())
        return a
    def bin(s,p):
        a=s.un()
        while s.pk()[0]==2 and PREC.get(s.pk()[1],0)>=p: o=s.pk()[1]; s.i+=1; a=('b',o,a,s.bin(PREC[o]+1))
        return a
    def un(s):
        k=s.pk()
        if k[0]==2 and k[1] in '-!~+': s.i+=1; return ('u',k[1],s.un())
        return s.post()
    def post(s):
        k=s.pk(); s.i+=1
        if k[0]==0: a=('n',k[1])
        elif k==(2,'('): a=s.expr(); s.eat(')')
        elif k[0]==1:
            if s.pk()==(2,'('):
                s.i+=1; A=[]
                while s.pk()!=(2,')'):
                    A.append(s.expr())
                    if s.pk()==(2,','): s.i+=1
                s.i+=1; a=('c',k[1])+tuple(A)
            else: a=('i',k[1])
        else: raise AssertionError(k)
        while True:
            if s.pk()==(2,'.'): s.i+=1; f=s.pk()[1]; s.i+=1; a=('f',a,f)
            elif s.pk()==(2,'['): s.i+=1; x=s.expr(); s.eat(']'); a=('x',a,x)
            else: return a
def pe(t): p=P(t); a=p.expr(); assert p.i==len(p.k),t; return a
def sh(e,top=False):
    k=e[0]
    if k in 'ni': return e[1]
    if k=='c': return e[1]+'('+', '.join(sh(x,True) for x in e[2:])+')'
    if k=='f': return sh(e[1])+'.'+e[2]
    if k=='x': return sh(e[1])+'['+sh(e[2],True)+']'
    if k=='u': r=e[1]+(sh(e[2]) if e[2][0]!='u' and not (e[2][0]=='n' and e[2][1][0]=='-') else '('+sh(e[2],True)+')')
    elif k=='b': r=sh(e[2])+' '+e[1]+' '+sh(e[3])
    else: r=sh(e[1])+' ? '+sh(e[2])+' : '+sh(e[3])
    return r if top else '('+r+')'
AS=re.compile(r'^\s*temp_(\d+) = (.*);$'); PA=re.compile(r'^\s*temp_(\d+)\.([xyzw]+) = (.*);$'); OU=re.compile(r'^\s*((?:out_attr\d+|gl_\w+)(?:\[\d+\])?(?:\.[xyzw]+)?) = (.*);$')
def stm(L,i,end):
    """Statements of L[i:end]."""
    out=[]
    def block(j):
        assert L[j].strip()=='{',L[j]; ind=L[j][:len(L[j])-len(L[j].lstrip())]; k=j+1
        while L[k]!=ind+'}': k+=1
        return j+1,k
    def cond(i,c):
        a,b=block(i+1); A=stm(L,a,b); i=b+1; B=[]
        if i<end and L[i].strip()=='else': a,b=block(i+1); B=stm(L,a,b); i=b+1
        elif i<end and L[i].strip().startswith('else if ('): x,i=cond(i,L[i].strip()[8:]); B=[x]
        return ['if',pe(c),A,B],i
    while i<end:
        w=L[i].strip()
        if not w: i+=1; continue
        if w.startswith('if ('): x,i=cond(i,w[3:]); out.append(x); continue
        if w=='do':
            a,b=block(i+1); A=stm(L,a,b); m=re.match(r'\s*while \((.*)\);$',L[b+1]); out.append(['do',A,pe(m[1])]); i=b+2; continue
        m=AS.match(L[i])
        if m: out.append(['=',int(m[1]),pe(m[2])]); i+=1; continue
        m=PA.match(L[i])
        if m: out.append(['p',int(m[1]),m[2],pe(m[3])]); i+=1; continue
        m=OU.match(L[i])
        if m: out.append(['o',m[1],pe(m[2])]); i+=1; continue
        assert not re.match(r'(else|if|do|while|for|switch|case|default|[{}])',w),w
        out.append(['e',w]); i+=1
    return out
DECL=re.compile(r'^\s*((?:precise |invariant )*)(float|int|uint|bool|double|[iub]?vec[234]) temp_(\d+);$')
class Shader:
    def __init__(s,t):
        i=t.index('void main()'); s.head=t[:i]; L=t[i:].split('\n'); assert L[1]=='{'; e=max(k for k,l in enumerate(L) if l=='}'); s.tail=L[e:]
        s.ty={}; B=[]
        for l in L[2:e]:
            m=DECL.match(l)
            if m: s.ty[int(m[3])]=(m[1],m[2])
            else: B.append(l)
        s.body=stm(B,0,len(B))
    def text(s,body=None):
        body=s.body if body is None else body; u=set(); used(body,u,True)
        o=['void main()','{']+['    %s%s temp_%d;'%(s.ty[n][0],s.ty[n][1],n) for n in sorted(u)]; pr(body,4,o); return s.head+'\n'.join(o+s.tail)
    def new(s,ty,prec='precise '): n=max(s.ty)+1; s.ty[n]=(prec if ty in('float','vec2','vec3','vec4') else '',ty); return n
def pr(S,ind,o):
    p=' '*ind
    for s in S:
        k=s[0]
        if k=='=': o.append('%stemp_%d = %s;'%(p,s[1],sh(s[2],True)))
        elif k=='p': o.append('%stemp_%d.%s = %s;'%(p,s[1],s[2],sh(s[3],True)))
        elif k=='o': o.append('%s%s = %s;'%(p,s[1],sh(s[2],True)))
        elif k=='if':
            o+=[p+'if (%s)'%sh(s[1],True),p+'{']; pr(s[2],ind+4,o); o.append(p+'}')
            if s[3]: o+=[p+'else',p+'{']; pr(s[3],ind+4,o); o.append(p+'}')
        elif k=='do': o+=[p+'do',p+'{']; pr(s[1],ind+4,o); o+=[p+'}',p+'while (%s);'%sh(s[2],True)]
        else: o.append(p+s[1])
def temps(e,out):
    if e[0]=='i':
        if e[1].startswith('temp_'): out.add(int(e[1][5:]))
    elif e[0]!='n':
        for x in e[1:]:
            if isinstance(x,tuple): temps(x,out)
def used(S,u,defs=False):
    for s in S:
        k=s[0]
        if k=='=': temps(s[2],u); defs and u.add(s[1])
        elif k=='p': temps(s[3],u); u.add(s[1])
        elif k=='o': temps(s[2],u)
        elif k=='if': temps(s[1],u); used(s[2],u,defs); used(s[3],u,defs)
        elif k=='do': used(s[1],u,defs); temps(s[2],u)
        else: u|={int(x) for x in re.findall(r'\btemp_(\d+)\b',s[1])}
    return u
def defs(S,d):
    for s in S:
        if s[0] in ('=','p'): d.add(s[1])
        elif s[0]=='if': defs(s[2],d); defs(s[3],d)
        elif s[0]=='do': defs(s[1],d)
    return d
EFFECT=re.compile(r'^(?:imageStore|imageAtomic\w*|atomic\w*|Store\w*|EmitVertex|barrier\w*)$')
def effect(e): return e[0]=='c' and bool(EFFECT.match(e[1])) or any(effect(x) for x in e[1:] if isinstance(x,tuple))
def dce(S,live):
    """S without what nobody reads; live: temps read behind it (changed to those read before it)."""
    out=[]
    for s in reversed(S):
        k=s[0]
        if k=='=':
            if s[1] not in live and not effect(s[2]): continue
            live.discard(s[1]); temps(s[2],live)
        elif k=='p':
            if s[1] not in live: continue
            temps(s[3],live)
        elif k=='o': temps(s[2],live)
        elif k=='if':
            a=set(live); b=set(live); A=dce(s[2],a); B=dce(s[3],b)
            if not A and not B: continue
            live.clear(); live|=a|b; temps(s[1],live); s=['if',s[1],A,B]
            if not A: s=['if',neg(s[1]),B,[]]
        elif k=='do':
            l=set(live); temps(s[2],l)
            while True:
                x=set(l); A=dce(s[1],x)
                if x<=l: break
                l|=x
            if not any(q[0] in ('o','p','e') or q[0] in('if','do') or (q[0]=='=' and q[1] in live) for q in A) and not defs(A,set())&live: continue
            live|=l; s=['do',A,s[2]]
        else: live|={int(x) for x in re.findall(r'\btemp_(\d+)\b',s[1])}
        out.append(s)
    return out[::-1]
def neg(c): return c[2] if c[0]=='u' and c[1]=='!' else ('u','!',c)
# ---- folding ----
def f32(x):
    try: return struct.unpack('f',struct.pack('f',x))[0]
    except OverflowError: return math.copysign(math.inf,x)
def num(e):
    """value of a number, else None: (kind, value) with kind f, i, u or b."""
    if e[0]=='n':
        t=e[1]
        if t.endswith('u'): return 'u',int(t[:-1],0)
        if t[:2]=='0x': return 'i',int(t,0)
        if re.fullmatch(r'-?\d+',t): return 'i',int(t)
        return 'f',float(t)
    if e==('i','true'): return 'b',True
    if e==('i','false'): return 'b',False
    if e[0]=='u' and e[1]=='-':
        v=num(e[2])
        if v and v[0] in 'fi': return v[0],-v[1]
    return None
def mk(k,v):
    if k=='b': return ('i','true' if v else 'false')
    if k=='f':
        v=f32(v)
        if v!=v or abs(v)==math.inf: return None
        a=abs(v); t='%.9g'%a
        if not re.search(r'[.e]',t): t+='.0'
        t=t.replace('e','E'); r=('n',t); return ('u','-',r) if v<0 or (v==0 and math.copysign(1,v)<0) else r
    if k=='u': return ('n','%du'%(v&0xffffffff))
    v=(v+(1<<31)&0xffffffff)-(1<<31); r=('n',str(abs(v))); return ('u','-',r) if v<0 else r
Z=('n','0.0'); ONE=('n','1.0')
def isf(e,x): v=num(e); return v is not None and v[0]=='f' and v[1]==x
def fold(e):
    """One node whose parts are folded already."""
    k=e[0]
    if k=='u':
        v=num(e[2])
        if v:
            if e[1]=='-' and v[0] in 'fi': return mk(v[0],-v[1])
            if e[1]=='!' and v[0]=='b': return mk('b',not v[1])
            if e[1]=='~' and v[0] in 'iu': return mk(v[0],~v[1])
        if e[1] in '-!' and e[2][0]=='u' and e[2][1]==e[1]: return e[2][2]
        return e
    if k=='b':
        o,a,b=e[1:]; x,y=num(a),num(b)
        if x and y and x[0]==y[0]:
            t,p,q=x[0],x[1],y[1]
            if o in('<','>','<=','>=','==','!='): return mk('b',{'<':p<q,'>':p>q,'<=':p<=q,'>=':p>=q,'==':p==q,'!=':p!=q}[o])
            if t=='b': return mk('b',{'&&':p and q,'||':p or q,'^^':p!=q}[o])
            if o in '+-*': r=mk(t,{'+':p+q,'-':p-q,'*':p*q}[o]); return r or e
            if o=='/' and t=='f' and q: return mk('f',p/q) or e
            if t in 'iu' and o in('&','|','^','<<','>>'): return mk(t,{'&':p&q,'|':p|q,'^':p^q,'<<':p<<(q&31),'>>':(p>>(q&31))}[o])
        if o=='*':
            if isf(a,0) or isf(b,0): return Z
            if isf(a,1): return b
            if isf(b,1): return a
            if isf(a,-1): return fold(('u','-',b))
            if isf(b,-1): return fold(('u','-',a))
        if o=='+':
            if isf(a,0): return b
            if isf(b,0): return a
        if o=='&&':
            for p,q in((x,b),(y,a)):
                if p: return q if p[1] else mk('b',False)
        if o=='||':
            for p,q in((x,b),(y,a)):
                if p: return mk('b',True) if p[1] else q
        if o=='&' and (x and x[1]==0 or y and y[1]==0): return a if x else b
        return e
    if k=='t':
        v=num(e[1])
        if v: return e[2] if v[1] else e[3]
        return e[2] if e[2]==e[3] else e
    if k=='f':
        if e[1][0]=='c' and e[1][1] in('vec2','vec3','vec4') and len(e[2])==1 and len(e[1])==2+int(e[1][1][3]): return e[1][2+'xyzw'.index(e[2])]
        return e
    if k=='c':
        n,A=e[1],e[2:]; V=[num(a) for a in A]
        if n=='fma':
            a,b,c=A
            if isf(a,0) or isf(b,0): return c
            if isf(c,0): return fold(('b','*',a,b))
            if isf(a,1): return fold(('b','+',b,c))
            if isf(b,1): return fold(('b','+',a,c))
            if V[0] and V[1]: return fold(('b','+',fold(('b','*',a,b)),c))
            return e
        if n in('clamp','min','max') and all(V) and len({v[0] for v in V})==1:
            q=[v[1] for v in V]; return mk(V[0][0],min(max(q[0],q[1]),q[2]) if n=='clamp' else min(q) if n=='min' else max(q))
        if n=='clamp' and isf(A[1],0) and isf(A[2],1) and rng(A[0]): lo,hi=rng(A[0]); return ONE if lo>=1 else Z if hi<=0 else A[0] if lo>=0 and hi<=1 else e
        if n in('min','max') and isf(A[0],0) and rng(A[1]): lo,hi=rng(A[1]); return (A[1] if lo>=0 else e) if n=='max' else (Z if lo>=0 else e)
        if len(A)==1 and V[0]:
            t,v=V[0]
            try:
                if t=='f':
                    if n in('exp2','log2','sqrt','inversesqrt','abs','trunc','floor','roundEven'): return mk('f',{'exp2':lambda:2.0**v,'log2':lambda:math.log2(v),'sqrt':lambda:math.sqrt(v),'inversesqrt':lambda:1/math.sqrt(v),'abs':lambda:abs(v),'trunc':lambda:float(math.trunc(v)),'floor':lambda:float(math.floor(v)),'roundEven':lambda:float(round(v))}[n]()) or e
                    if n=='int': return mk('i',int(v))
                    if n=='uint' and v>=0: return mk('u',int(v))
                    if n=='floatBitsToInt': return mk('i',struct.unpack('i',struct.pack('f',v))[0])
                    if n=='floatBitsToUint': return mk('u',struct.unpack('I',struct.pack('f',v))[0])
                if t in 'iu':
                    if n=='float': return mk('f',float(v))
                    if n=='int': return mk('i',v)
                    if n=='uint': return mk('u',v)
                    if n in('intBitsToFloat','uintBitsToFloat'): return mk('f',struct.unpack('f',struct.pack('I',v&0xffffffff))[0]) or e
            except (ValueError,ZeroDivisionError,OverflowError): return e
        if n=='abs' and rng(A[0]) and rng(A[0])[0]>=0: return A[0]
        if n=='exp2' and A[0][0]=='c' and A[0][1]=='log2': return A[0][2] if A[0][2][0]=='c' and A[0][2][1]=='abs' else fold(('c','max',Z,A[0][2]))
        return e
    return e
RANGE={} # temp -> (lowest, highest), what is known of it
def rng(e):
    v=num(e)
    if v and v[0]=='f': return v[1],v[1]
    if e[0]=='i': return RANGE.get(e[1])
    if e[0]=='c':
        n=e[1]
        if n=='clamp': a,b=num(e[3]),num(e[4]); return (a[1],b[1]) if a and b else None
        if n in('abs','sqrt','inversesqrt','exp2'): return 0.0,math.inf
        if n=='min':
            a,b=rng(e[2]),rng(e[3]); return (min(a[0],b[0]),min(a[1],b[1])) if a and b else None
        if n=='max':
            a,b=rng(e[2]),rng(e[3])
            if a and b: return max(a[0],b[0]),max(a[1],b[1])
            a=a or b; return (a[0],math.inf) if a else None
        if n=='fma':
            a,b,c=(rng(x) for x in e[2:])
            if a and b and c:
                if math.inf in(abs(a[0]),abs(a[1]),abs(b[0]),abs(b[1])): return (c[0],math.inf) if a[0]>=0 and b[0]>=0 else None
                p=[x*y for x in a for y in b]; return min(p)+c[0],max(p)+c[1]
        return None
    if e[0]=='b':
        a,b=rng(e[2]),rng(e[3])
        if a and b:
            if e[1]=='+': return a[0]+b[0],a[1]+b[1]
            if e[1]=='-': return a[0]-b[1],a[1]-b[0]
            if e[1]=='*':
                if math.inf in(abs(a[0]),abs(a[1]),abs(b[0]),abs(b[1])): return (0.0,math.inf) if a[0]>=0 and b[0]>=0 else None
                p=[x*y for x in a for y in b]; return min(p),max(p)
        return None
    if e[0]=='u' and e[1]=='-': a=rng(e[2]); return (-a[1],-a[0]) if a else None
    if e[0]=='t': a,b=rng(e[2]),rng(e[3]); return (min(a[0],b[0]),max(a[1],b[1])) if a and b else None
    return None
CONST={} # game constants taken as known: expression -> number
def sub(e,env):
    """e with what env (temp -> number) and CONST know put in, folded."""
    if e[0]=='n': return e
    if e[0]=='i':
        if e[1].startswith('temp_'): return env.get(int(e[1][5:]),e)
        return e
    if e[0] in 'fx':
        r=CONST.get(e)
        if r is not None: return r
    q=tuple(sub(x,env) if isinstance(x,tuple) else x for x in e)
    return fold(q)
def simplify(S,env,ty):
    """Folds the statements; env (temp -> number or plain copy) is brought up to date."""
    out=[]
    for s in S:
        k=s[0]
        if k=='=':
            e=sub(s[2],env); n=s[1]; kill(env,n)
            if num(e) is not None: env[n]=e
            r=rng(e) if ty.get(n,('',''))[1]=='float' else None; name='temp_%d'%n
            if r: RANGE[name]=r
            else: RANGE.pop(name,None)
            out.append(['=',n,e])
        elif k=='p': kill(env,s[1]); RANGE.pop('temp_%d'%s[1],None); out.append(['p',s[1],s[2],sub(s[3],env)])
        elif k=='o': out.append(['o',s[1],sub(s[2],env)])
        elif k=='if':
            c=sub(s[1],env); v=num(c)
            if v: out+=simplify(s[2] if v[1] else s[3],env,ty); continue
            a=dict(env); b=dict(env); r0=dict(RANGE); A=simplify(s[2],a,ty); ra=dict(RANGE); RANGE.clear(); RANGE.update(r0); B=simplify(s[3],b,ty); rb=dict(RANGE); RANGE.clear()
            for t in ra:
                if t in rb: RANGE[t]=(min(ra[t][0],rb[t][0]),max(ra[t][1],rb[t][1]))
            env_=dict((t,x) for t,x in a.items() if b.get(t)==x); env.clear(); env.update(env_); out.append(['if',c,A,B])
        elif k=='do':
            for t in defs(s[1],set()): kill(env,t); RANGE.pop('temp_%d'%t,None)
            e2=dict(env); r0=dict(RANGE); A=simplify(s[1],e2,ty); c=sub(s[2],e2); RANGE.clear(); RANGE.update(r0); out.append(['do',A,c])
            for t in defs(s[1],set()): kill(env,t); RANGE.pop('temp_%d'%t,None)
        else: out.append(s)
    return out
def kill(env,n): env.pop(n,None)
def walk(e,f):
    f(e)
    for x in e[1:]:
        if isinstance(x,tuple): walk(x,f)
def cu(c,i,ch): return ('f',('x',('f',('i','fp_c%d'%c),'data'),('n',str(i))),ch)
def every(S):
    for s in S:
        yield s
        if s[0]=='if': yield from every(s[2]); yield from every(s[3])
        elif s[0]=='do': yield from every(s[1])
def exprs(s): return [x for x in s[1:] if isinstance(x,tuple)]
def constants(S):
    r=set()
    def f(e):
        if e[0]=='f' and e[1][0]=='x' and e[1][1][0]=='f' and e[1][1][1][0]=='i' and num(e[1][2]): r.add((e[1][1][1][1],num(e[1][2])[1],e[2]))
    for s in every(S):
        for x in exprs(s): walk(x,f)
    return r
if __name__=='__main__':
    for f in sys.argv[1:]:
        t=open(f).read(); s=Shader(t); x=s.text(); y=Shader(x).text(); print(f[-40:],len(t),len(x),'same again' if x==y else 'DIFFERENT')
