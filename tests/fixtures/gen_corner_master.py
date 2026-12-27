import struct,sys,math,random
d=sys.argv[1]; secs=20; sr=48000; n=secs*sr
beds=["L","R","C","LFE","Lss","Rss","Lrs","Rrs","Lts","Rts"]
corners=[(x,y,z) for z in(0,1) for y in(1,-1) for x in(-1,1)]
random.seed(1)
with open(d+"/t.atmos","w") as f:
    f.write("version: 0.5.1\npresentations:\n  - type: home\n    simplified: false\n    metadata: t.atmos.metadata\n    audio: t.atmos.audio\n    offset: 0.0\n    fps: 24\n    scBedConfiguration: [3]\n    creationTool: atmosphere\n    creationToolVersion: 0.1.0\n    bedInstances:\n      - channels:\n")
    for i,b in enumerate(beds): f.write(f"          - channel: {b}\n            ID: {i}\n")
    f.write("    objects:\n      - ID: 10\n      - ID: 11\n")
with open(d+"/t.atmos.metadata","w") as f:
    f.write("sampleRate: 48000\nevents:\n")
    def common(ramp): f.write(f"    importance: 1.0\n    gain: 0\n    rampLength: {ramp}\n    trimBypass: false\n")
    for i in range(10):
        f.write(f"  - ID: {i}\n    samplePos: 0\n    active: true\n"); common(0); f.write("    headTrackMode: undefined\n    binauralRenderMode: undefined\n")
    for k in range(8):
        for o in (10,11):
            p=corners[(k+(o-10)*3)%8]
            f.write(f"  - ID: {o}\n    samplePos: {k*2*sr}\n    active: true\n    pos: [{p[0]}, {p[1]}, {p[2]}]\n    snap: false\n    elevation: true\n    zones: all\n    size: 0.0\n"); common(0)
            f.write("    dialog: -1\n    music: -1\n    screenFactor: 0.0\n    depthFactor: 0.25\n    headTrackMode: undefined\n    binauralRenderMode: undefined\n")
ch=12
with open(d+"/t.atmos.audio","wb") as f:
    f.write(b"caff"+struct.pack(">HH",1,0)+b"desc"+struct.pack(">q",32)+struct.pack(">d4sIIIII",sr,b"lpcm",2,ch*3,1,ch,24)+b"data"+struct.pack(">q",4+n*ch*3)+b"\0\0\0\0")
    z=b"\0\0\0"
    for i in range(n):
        a=(int(1.5e6*math.sin(2*math.pi*440*i/sr))).to_bytes(3,"little",signed=True); b=random.randint(-900000,900000).to_bytes(3,"little",signed=True)
        f.write(z*10+a+b)
