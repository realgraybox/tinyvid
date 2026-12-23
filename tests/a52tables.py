# Prints the tables of A/52:2018 as C, from the text of the PDF, and checks them
# against each other (5.18 against its formula, 7.12 against 7.13):
#   pdftotext -layout A52-2018.pdf a52.txt; python3 tests/a52tables.py a52.txt
import re,sys
t=open(sys.argv[1]).read()
def sec(a,b): i=t.rindex(a); return t[i:t.index(b,i)]
def grid(s,pat,n):
    o=[]
    for m in re.finditer(r'A=(\d+)((?:\s+'+pat+')+)',s):
        assert int(m[1])*10==len(o),(m[1],len(o)); o+=m[2].split()
    assert len(o)==n,len(o); return o
w=grid(sec('Table 7.33 Transform Window','6) Overlap'),r'[01]\.\d{5}',256)
la=[int(v,16) for v in grid(sec('Table 7.14 Log-Addition','Table 7.15'),r'0x[0-9a-f]{4}',256)]
h={}
for m in re.finditer(r'(?<![0-9a-fx])(\d+)\s+0x([0-9a-f]{4})\s+0x([0-9a-f]{4})\s+0x([0-9a-f]{4})',sec('Table 7.15 Hearing','Table 7.16')): h[int(m[1])]=[int(x,16) for x in m.groups()[1:]]
assert sorted(h)==list(range(50))
bt={}
for l in sec('Table 7.16 Bit Allocation Pointer','Table 7.17').split('\n'):
    v=l.split()
    if len(v)==4 and all(x.isdigit() for x in v): bt[int(v[0])]=int(v[1]); bt[int(v[2])]=int(v[3])
assert sorted(bt)==list(range(64))
bn={}
for l in sec('Table 7.12 Banding','Table 7.13').split('\n'):
    v=l.split()
    if len(v)==6 and all(x.isdigit() for x in v): bn[int(v[0])]=(int(v[1]),int(v[2])); bn[int(v[3])]=(int(v[4]),int(v[5]))
assert sorted(bn)==list(range(50))
b=[bn[i][0] for i in range(50)]+[253]
assert all(b[i+1]-b[i]==bn[i][1] for i in range(50))
mt=[int(x) for x in re.findall(r'\b\d+\b',' '.join(m[1] for m in re.finditer(r'A=\d+((?:\s+\d+)+)',sec('Table 7.13 Bin','Table 7.14'))))]
assert mt[:253]==[k for k in range(50) for _ in range(bn[k][1])];
def out(n,v,k=10,f=str):
    print(n+' = {');
    for i in range(0,len(v),k): print('    '+', '.join(f(x) for x in v[i:i+k])+(',' if i+k<len(v) else ''))
    print('};')
if __name__=='__main__':
    out('static const uint8_t band_start[51]',b,17); out('static const uint8_t log_add[256]',la,16)
    for j in range(3): out('hth%d'%j,[h[i][j] for i in range(50)],10,lambda x:'0x%03x'%x)
    out('static const uint8_t bap_tab[64]',[bt[i] for i in range(64)],16)
    out('static const float window[256]',w,8,lambda x:x+'f')
    fs=[]
    for m in re.finditer(r'‘[01]{6}’ \((\d+)\)\s+(\d+) kbps\s+(\d+)\s+(\d+)\s+(\d+)',sec('Table 5.18 Frame Size Code Table','5.4.4.2')): fs.append([int(x) for x in m.groups()])
    assert len(fs)==38
    for i,(g,k,a,c,d) in enumerate(fs): assert (a,c,d)==(3*k,k*320//147+(i&1),2*k),i
    print('rates',[r[1] for r in fs[::2]],'table 5.18 = formula: ok')
