# Small fake GTA III and Vice City disks (InstallShield v6 cabs in .bin/.cue, GTA III's inside .zip files), to try
# installing, cancelling and the file check without the real disks. Needs genisoimage.
# Usage: CTE_EXES=<folder with gta3.exe and gta-vc.exe> python3 fakedisks.py   (in an empty folder; makes ./disks)
import struct,hashlib,os,subprocess,zipfile,shutil
def cab(files,group,out):   # files: [(dir,name,bytes)]
    dirs=sorted({f[0] for f in files}); strs=b''; ft_dirs=len(dirs); n=len(files)
    data=bytearray(); base=20+64; offs=[]
    for d,nm,b in files: offs.append(base+len(data)); data+=b
    table=4*(ft_dirs+n); s=bytearray(); pos={}
    def add(t):
        if t not in pos: pos[t]=table+len(s); s.extend(t.encode('latin1')+b'\0')
        return pos[t]
    dt=[add(d) if d else add('') for d in dirs]; names=[add(f[1]) for f in files]
    if len(s)%4: s+=b'\0'*(4-len(s)%4)
    ft2=table+len(s)
    fd=b''
    for i,(d,nm,b) in enumerate(files):
        fd+=struct.pack('<HQQQ',0,len(b),len(b),offs[i])+hashlib.md5(b).digest()+b'\0'*16+struct.pack('<IH',names[i],dirs.index(d))+b'\0'*12+struct.pack('<IIBH',0,0,0,1)
    fd=b''.join(fd[i:i+0x57] for i in range(0,len(fd),0x57)); assert len(fd)==0x57*n
    desc=bytearray(0x400); ftoff=0x400
    # group list at desc+0x340
    struct.pack_into('<I',desc,0x0C,ftoff); p=0x0C+8+8
    struct.pack_into('<I',desc,p,ft_dirs); p+=12; struct.pack_into('<I',desc,p,n); p+=4; struct.pack_into('<I',desc,p,ft2); p+=4+0x0E
    struct.pack_into('<I',desc,p,0x340)
    struct.pack_into('<III',desc,0x340,0,0x350,0)
    struct.pack_into('<I',desc,0x350,0x380); struct.pack_into('<ii',desc,0x350+4+0x12,0,n-1)
    g=group.encode(); desc[0x380:0x380+len(g)]=g
    hdr=struct.pack('<IIIII',0x28635349,0x01006000,0,0x200,0); hdr=hdr.ljust(0x200,b'\0')+bytes(desc)+struct.pack('<%dI'%(ft_dirs+n),*(dt+[0]*n))+bytes(s)+fd
    vol=struct.pack('<IIIIQQQQQQ',0,0,0,n-1,offs[0],len(files[0][2]),len(files[0][2]),offs[-1],len(files[-1][2]),len(files[-1][2]))
    assert len(vol)==64
    open(out+'/data1.hdr','wb').write(hdr); open(out+'/data1.cab','wb').write(struct.pack('<IIIII',0x28635349,0x01006000,0,0x200,0)+vol+bytes(data))
def iso(d,label,out): subprocess.check_call(['genisoimage','-quiet','-J','-allow-lowercase','-iso-level','3','-V',label,'-o',out,d])
def raw(i,out):
    with open(i,'rb') as f, open(out,'wb') as o:
        while True:
            b=f.read(2048)
            if not b: break
            o.write(b'\0'+b'\xff'*10+b'\0'+b'\0\2\0\1'+b.ljust(2048,b'\0')+b'\0'*288)
def cue(binn,out): open(out,'w').write('FILE "%s" BINARY\r\n  TRACK 01 MODE1/2352\r\n    INDEX 01 00:00:00\r\n'%binn)
X=os.path.join(os.environ['CTE_EXES'],'')
def setup():
    for d in('i3','p3','iv','pv','disks'): shutil.rmtree(d,ignore_errors=True); os.mkdir(d)
    big=os.urandom(1<<20)
    cab([('','gta3.exe',open(X+'gta3.exe','rb').read()),('','gta3.ini',b'1.0\r\n1.0\r\n'),('models','gta3.img',big*300),('data','handling.cfg',b'; x\r\n'*999),('data\\maps','a.ipl',b'inst\r\n'*50)],'App Executables','i3')
    for w in('head','class','kjah','rise'): os.makedirs('p3/audio',exist_ok=True); open('p3/audio/%s.wav'%w,'wb').write(big[:500000])
    cab([('','gta-vc.exe',open(X+'gta-vc.exe','rb').read()),('models','gta3.img',big*40),('data','handling.cfg',b'; y\r\n'*999),('data\\maps\\club','CLUB.ipl',b'inst\r\n'*50)],'App Executables','iv')
    os.makedirs('pv/Audio'); open('pv/Audio/flash.adf','wb').write(big[:900000])
    for a,l,n in(('i3','GTAIII','GTA III Install'),('p3','GTA3_audio','GTA III Play')):
        iso(a,l,'t.iso'); raw('t.iso',n+'.bin'); cue(n+'.bin',n+'.cue')
        with zipfile.ZipFile('disks/gta 3 %s.zip'%('install' if a=='i3' else 'play'),'w',zipfile.ZIP_DEFLATED,compresslevel=1) as z: z.write(n+'.bin'); z.write(n+'.cue')
        os.remove(n+'.bin'); os.remove(n+'.cue')
    iso('iv','GTA_VICE_CITY','t.iso'); raw('t.iso','disks/vci.bin'); cue('vci.bin','disks/vci.cue')
    iso('pv','VICE_CITY_PLAY','t.iso'); raw('t.iso','disks/vcp.bin'); cue('vcp.bin','disks/vcp.cue'); os.remove('t.iso')
setup()
