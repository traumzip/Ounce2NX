"""The other versions of a game's shaders (include/o2n/nvn_pack.h O2N_PACK_VERS), made from its translated GLSL:
1 for runs of the same draw sent as one, 2 lighter, 3 and 4 the same two for half the pixels across, 5 and 6 instead of
those where the half build needs a text of its own. PATCH: what is done to a module
after uam. o2n_fast.py puts them together."""
import re,struct
LOC,LIST=30,12
def inst(g,vs):
    """The instanced build of a shader, or None."""
    c='vp_c4' if vs else 'fp_c4'; ix_=re.findall(r'\b%s\.data\[([^\]]*)\]'%c,g)
    if not ix_ or any(not re.fullmatch(r'\d+|0x[0-9A-Fa-f]+',x) or int(x,0)>15 for x in ix_): return None
    if re.search(r'location = %d\b'%LOC,g) or (vs and ('gl_InstanceID' in g or 'gl_BaseInstance' in g or re.search(r'binding = %d, std140'%LIST,g))): return None
    g=re.sub(r'\b%s\.data\[([^\]]*)\]'%c,r'%s.data[oi_at + \1]'%c,g); i=g.index('void main()')
    if vs:
        dec='layout (binding = %d, std140) uniform _oi_list { uvec4 data[16]; } oi_list;\nlayout (location = %d) flat out int oi_out;\nint oi_at;\n\n'%(LIST,LOC)
        g=g[:i]+dec+g[i:]; j=g.index('{',g.index('void main()'))+1
        return g[:j]+'\n    uint oi = uint(gl_InstanceID);\n    oi_at = int(((oi_list.data[oi >> 4u][(oi >> 2u) & 3u] >> ((oi & 3u) * 8u)) & 255u) * 16u);\n    oi_out = oi_at;'+g[j:]
    return g[:i]+'layout (location = %d) flat in int oi_in;\n#define oi_at oi_in\n\n'%LOC+g[i:]
def bias(t,b_):
    """texture(s, uv) of plain 2D textures with a LOD bias."""
    S_=set(re.findall(r'uniform sampler2D(?:Array)? (\w+);',t)); i=t.index('void main()'); out=[t[:i]]; at=i; n_=0
    for m_ in re.finditer(r'(?<![\w.])texture\((\w+), ',t):
        if m_.start()<i or m_[1] not in S_: continue
        d_=1; j=m_.end(); own=False
        while d_: d_+=(t[j]=='(')-(t[j]==')'); own|=d_==1 and t[j]==','; j+=1
        if own: continue # has a bias of its own
        out.append(t[at:j-1]+', %s)'%b_); at=j; n_+=1
    return ''.join(out)+t[at:],n_
def half(t,sample,ao=False):
    i=t.index('void main()'); h_,b_=t[:i],t[i:]; b_=re.sub(r'gl_FragCoord\.xy\b','vec2(gl_FragCoord.x, gl_FragCoord.y)',b_)
    assert 'gl_FragCoord' not in h_ and not re.search(r'gl_FragCoord(?!\.[xyzw]\b)',b_) and not re.search(r'gl_FragCoord\.x\s*=(?!=)',b_)
    b_=b_.replace('gl_FragCoord.x','(gl_FragCoord.x * 2.0 - 0.5)' if ao else '(gl_FragCoord.x * 2.0)'); assert not re.search(r'[\w)]\s*[*/]\s*dFdx\(',b_)
    t=h_+re.sub(r'\bdFdx\(','0.5 * dFdx(',b_)
    if not ao: t=bias(t,'-0.75' if sample else '-0.5')[0]
    if sample: t=re.sub(r'^(layout \(location = \d+\)) (?!flat)((?:noperspective )?in )',r'\1 sample \2',t,flags=re.M)
    return t
def persample(mod):
    """Sets the program's once-a-sample flag and lets every interpolation be at the sample."""
    m_=bytearray(mod); p=struct.unpack('<6I',m_[:24]); m_[p[4]+27]=1; a=p[2]+0x80; n_=0
    for i in range(a+8,p[2]+p[3]-7,8):
        if ((i-a)//8)%4==0: continue
        w=struct.unpack_from('<Q',m_,i)[0]
        if w>>56==0xE0 and (w>>54&3)!=2 and (w>>52&3)==0: struct.pack_into('<Q',m_,i,w|1<<52); n_+=1
    return bytes(m_)
def centroid(d,h=0):
    d=bytearray(d); p=struct.unpack('<6I',d[h:h+24]); s=h+p[2]+0x80
    for i in range(s+8,h+p[2]+p[3]-7,8):
        if ((i-s)//8)%4==0: continue
        w=struct.unpack_from('<Q',d,i)[0]
        if w>>56==0xE0 and (w>>54&3)!=2 and not w>>52&3: struct.pack_into('<Q',d,i,w|1<<52)
    return bytes(d)
def lean_vs_text(s):
    t=re.sub(r'^\s*out_attr(?!0\b)\d+\.[xyzw] = .*;\n','',s,flags=re.M); return re.sub(r'^layout \(location = [1-9]\d*\) out vec4 out_attr\d+;\n','',t,flags=re.M)
def solid(t):
    t,n=re.subn(r'(temp_\d+ = )\(int\(\(uint\(temp_\d+ & 0x550000\)\) >> 15\)\) \+ \(temp_\d+ & 85\) >= (temp_\d+) \|\| !\(\2 != 0\);',r'\1\2 < 128;',t); assert n==1 and '* 256.0))' in t; return t
def turn(t):
    d=dict(re.findall(r'^    (temp_\d+) = (.*);$',t,re.M)); m=[x for x in re.findall(r'fma\((temp_\d+), 3\.0, (temp_\d+)\)',t) if d[x[0]].startswith('float(!(') and re.fullmatch(r'float\(temp_\d+ \* temp_\d+\)',d[x[1]])]
    assert len(m)==1,m; e='fma(%s, 3.0, %s)'%m[0]; assert t.count(e)==1; r=[k for k,v in d.items() if v==e]
    n=len(re.findall(r'fma\(%s, (?:10\.0|temp_\d+), '%r[0],t)) if r else t.count('fma(%s, 10.0, '%e); assert n>=1
    # (a temp there: 10.0 on the way that samples, a leftover on the one that does not)
    if r: assert n==len(re.findall(r'\b%s\b'%r[0],t))-1-t.count('float %s;'%r[0]),(n,r)
    # x counts pairs here; pi / 80, times 10 in the shader
    return t.replace(e,'(float(((int(gl_FragCoord.y) & 3) * 2 + (int(gl_FragCoord.x) & 1) * 5) & 7) * 0.0392699082)'),n
T=r'temp_\d+'
def lean(src, level):
    """(text, {rule: hits})"""
    h=dict(shadow=0,plane=0,blend=0,probe=0,spec=0)
    head,body=src[:src.index('void main()')],src[src.index('void main()'):]
    shadow=set(re.findall(r'uniform sampler2DArrayShadow (\w+);',head)); arr=set(re.findall(r'uniform sampler2DArray (\w+);',head)); cube=set(re.findall(r'uniform samplerCubeArray (\w+);',head))
    L=body.split('\n')
    for i,l in enumerate(L):
        m=re.match(r'(\s*%s = )texture\((\w+), vec4\(.*\)\);$'%T,l)
        if m and m[2] in shadow: L[i]=m[1]+'1.0;'; h['shadow']+=1
        if level>1 and re.match(r'\s*%s = abs\(.*0\.000500000024\)+;$'%T,l): L[i]=l[:l.index('=')]+'= 0.0;'; h['spec']+=1
    # triplanar: three weights p * n with n = 1 / (a + (b + c))
    for i,l in enumerate(L):
        m=re.match(r'\s*(%s) = 1\.0 / \((%s) \+ \((%s) \+ (%s)\)\);$'%(T,T,T,T),l)
        if not m: continue
        W={}
        for j in range(i+1,min(i+40,len(L))):
            q=re.match(r'\s*(%s) = (%s) \* (%s);$'%(T,T,T),L[j])
            if q and ({q[2],q[3]}-{m[1]}) <= {m[2],m[3],m[4]} and m[1] in (q[2],q[3]): W[q[1]]=j
        if len(W)!=3: continue
        end=max(W.values()); text='\n'.join(L); tex=re.compile(r'(\s*)(%s) = (texture\((\w+), vec3\((%s), (%s), float\(int\(%s\)\)\)\))\.([xyzw]+);$'%(T,T,T,T))
        uv={}; found=[]
        for k,x in enumerate(L):
            t=tex.match(x)
            if t and t[4] in arr:
                found.append((k,t))
                u=set(re.findall(r'(?:fma\((%s), %s\.|\b(%s) \* %s\.)'%(T,t[2],T,t[2]),text)); u={a or b for a,b in u}&set(W)
                if len(u)==1: uv.setdefault((t[5],t[6]),set()).update(u)
        if not found or any(len(uv.get((t[5],t[6]),()))!=1 for _,t in found): continue
        move=[]; names=set()
        for k,t in found:
            w=next(iter(uv[t[5],t[6]])); n=len(t[7])
            L[k]='%s%s = (%s > 0.0) ? %s.%s : vec%d(0.0);'%(t[1],t[2],w,t[3],t[7],n); h['plane']+=1
            if k<end: move.append(k); names.add(t[2])
        for k in range(end+1):
            c=re.match(r'\s*%s = (%s)\.[xyzw];$'%(T,T),L[k])
            if c and c[1] in names: move.append(k); names.add(L[k].split()[0])
        move=sorted(set(move)); keep=[k for k in range(end+1) if k not in move]
        assert not any(re.search(r'\b%s\b'%n,L[k]) for k in keep if '=' in L[k] or '(' in L[k] for n in names),'moved value used early'
        a,b,c=W; ind=re.match(r'\s*',l)[0]; th='0.02' if level==1 else '0.2'
        fix=ind+'{ float wa = max(%s - %s, 0.0), wb = max(%s - %s, 0.0), wc = max(%s - %s, 0.0), ws = 1.0 / (wa + wb + wc); %s = wa * ws; %s = wb * ws; %s = wc * ws; }'%(a,th,b,th,c,th,a,b,c)
        L=[L[k] for k in keep]+[fix]+[L[k] for k in move]+L[end+1:]
        # second material: only where its share is not next to nothing
        ne=[k for k,x in enumerate(L) if re.match(r'\s*%s = (%s) != (%s);$'%(T,T,T),x)]
        share=re.findall(r'\((%s)\)\) \+ 1\.0\) \* fma\(fma\(|\(-\((%s)\)\) \+ 1\.0\) \* fma\('%(T,T),'\n'.join(L)); share={x for p in share for x in p if x}
        half=set(re.findall(r'= (%s) >= 0\.5;'%T,'\n'.join(L)))
        s=share&half if share&half else half
        if len(ne)==1 and len(s)==1:
            s=next(iter(s)); eq='0.02' if level==1 else '0.1'; k=ne[0]
            if any(re.match(r'\s*%s = '%s,x) for x in L[:k]):
                L[k]=L[k][:-1].replace('= ','= (',1)+') && %s > %s;'%(s,eq); h['blend']+=1
                pr=re.compile(r'(\s*)(%s) = (textureLod\((\w+), vec4\((.*), float\(int\((%s)\)\)\), (.*)\))\.xyz;$'%(T,T)); first={}
                for j,x in enumerate(L):
                    p=pr.match(x)
                    if p and p[4] in cube:
                        key=(p[5],p[7])
                        if key in first: L[j]='%s%s = (%s > %s) ? %s.xyz : %s;'%(p[1],p[2],s,eq,p[3],first[key]); h['probe']+=1
                        else: first[key]=p[2]
        break
    body='\n'.join(L)
    return head+body,h
TEMP=r'temp_\d+'
def matte(t):
    """A plant without the sun's glints, which reads its reflection once."""
    L=t.split('\n'); first=next((i for i,l in enumerate(L) if l.strip()=='do'),len(L)); h=dict(glint=0,sky=0,probe=0)
    for i,l in enumerate(L):
        q=re.match(r'(\s*%s = ).*3\.14159274, 9\.99999975E-05\)+;$'%TEMP,l)
        if q and i<first: L[i]=q[1]+'0.0;'; h['glint']+=1
    sky=None; probe={}
    for i,l in enumerate(L):
        q=re.match(r'(\s*)(%s) = textureLod\((\w+), vec3\(.*\), (.*)fp_c8\.data\[25\]\.w\)\.xyz;$'%TEMP,l)
        if q:
            if not q[4]: sky=q[2]
            elif sky: L[i]='%s%s = %s;'%(q[1],q[2],sky); h['sky']+=1
        q=re.match(r'(\s*)(%s) = textureLod\((\w+), vec4\(.*, float\(int\((%s)\)\)\), (.*)\)\.xyz;$'%(TEMP,TEMP),l)
        if q:
            if q[5]=='4.0': probe[q[3],q[4]]=q[2]
            elif (q[3],q[4]) in probe: L[i]='%s%s = %s;'%(q[1],q[2],probe[q[3],q[4]]); h['probe']+=1
    assert h['glint']==1 and h['sky']==1 and h['probe']>=1,h
    return '\n'.join(L)
PATCH={None:lambda x:x,'centroid':centroid,'persample':persample}
