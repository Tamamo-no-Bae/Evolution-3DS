import sys, time, collections
sys.path.insert(0, 'tools')
from peimg import Image
from discover import Program, discover
t=time.time()
exe=Image('orig/EvolutionContinue.exe','EVOLUTIONCONTINUE.EXE')
mfc=Image('orig/MFC42.DLL','MFC42.DLL',0x00600000)
irt=Image('orig/MSVCIRT.DLL','MSVCIRT.DLL',0x00700000)
prog=Program([exe,mfc,irt])
init=[exe.entry, mfc.entry, irt.entry]
byname={'MFC42.DLL':mfc,'MSVCIRT.DLL':irt}
for iat,(im,dll,name,o) in prog.import_by_iat.items():
    if dll in byname:
        d=byname[dll]; va=d.exports_name.get(name) if name else d.exports_ord.get(o)
        if va is None: print('unresolved',dll,name,o)
        else: init.append(va)
r=discover(prog,init)
print('rounds',r,'funcs',len(prog.funcs),'insns',len(prog.insn),'bad funcs',sum(f.bad for f in prog.funcs.values()),'time',time.time()-t)
c=collections.Counter(); per=collections.Counter()
for f in prog.funcs.values():
    for a in f.addrs: per[a]+=1
for a in per: c[prog.insn[a].mnemonic]+=1
dup=sum(per.values())-len(per)
print('dup insn', dup)
print(c.most_common())
