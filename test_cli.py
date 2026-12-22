"""End-to-end checks: python test_cli.py [path/to/paperback-cli]. Stdlib only."""
from pathlib import Path
import hashlib, os, random, struct, subprocess, sys, tempfile, zlib

EXE = str(Path(sys.argv[1] if len(sys.argv)>1 else ('paperback-cli.exe' if os.name=='nt' else './paperback-cli')).resolve())

def run(*args, code=0, cwd=None):
    p=subprocess.run([EXE,*map(str,args)],capture_output=True,text=True,timeout=180,cwd=cwd)
    assert p.returncode==code,(args,p.returncode,p.stdout,p.stderr)
    return p

def bmp(path):
    b=bytearray(path.read_bytes())
    w,h=struct.unpack_from('<ii',b,18)
    off=struct.unpack_from('<I',b,10)[0]
    return b,w,h,off,(w+3)&~3

def rotated(src,dst):
    b,w,h,off,stride=bmp(src)
    pixels=bytes(b[off:])
    for y in range(h):
        b[off+y*stride:off+y*stride+w]=pixels[(h-1-y)*stride:(h-1-y)*stride+w][::-1]
    dst.write_bytes(b)

with tempfile.TemporaryDirectory(prefix='paperback-test-',dir='.') as folder:
    root=Path(folder)
    source=root/'input.bin'; original=bytes(range(256))*16;source.write_bytes(original)
    page=root/'page.bmp';output=root/'out.bin'
    run('--encode','-i',source,'-o',page,'--dpi',100)
    b,w,h,off,stride=bmp(page)
    assert (w,h)==(2480,3508)
    assert struct.unpack_from('<ii',b,38)==(11811,11811)
    for y in range(h):
        row=b[off+y*stride:off+y*stride+w]
        assert all(v==255 for v in row[:118])
        assert all(v==255 for v in row[w-118:])
        if y<118 or y>=h-118: assert all(v==255 for v in row)
    run('--decode','-i',page,'-o',output);assert output.read_bytes()==original
    turn=root/'turned.bmp';rotated(page,turn)
    run('--decode','-i',turn,'-o',output);assert output.read_bytes()==original
    # PNG and JPEG are read as they are, without converting to BMP first. The
    # PNG is built here from the page; the JPEG is a 1.5-degree turned 80x80mm
    # page of bytes 0..255 at -d 100, saved by Pillow at quality 75.
    palette=bytes(b[54+4*i] for i in range(256))
    rows=(b'\0'+bytes(b[off+(h-1-y)*stride:off+(h-1-y)*stride+w]).translate(palette) for y in range(h))
    chunk=lambda t,d:struct.pack('>I',len(d))+t+d+struct.pack('>I',zlib.crc32(t+d))
    png=root/'page.png'
    png.write_bytes(b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',w,h,8,0,0,0,0))+chunk(b'IDAT',zlib.compress(b''.join(rows)))+chunk(b'IEND',b''))
    run('--decode','-i',png,'-o',output);assert output.read_bytes()==original
    png.unlink()
    run('--decode','-i',Path(__file__).resolve().parent/'test_page.jpg','-o',output);assert output.read_bytes()==bytes(range(256))
    heic=root/'photo.heic';heic.write_bytes(b'\0\0\0\x18ftypheic'+bytes(16))
    p=run('--decode','-i',heic,'-o',output,code=1);assert 'HEIC is not supported' in p.stdout+p.stderr,p.stdout
    # Top-down BMP and default 256-entry palette are both valid BMP variants.
    top=bytearray(b);struct.pack_into('<i',top,22,-h);struct.pack_into('<I',top,46,0)
    top[off:]=b''.join(b[off+y*stride:off+(y+1)*stride] for y in reversed(range(h)))
    topfile=root/'top.bmp';topfile.write_bytes(top)
    run('--decode','-i',topfile,'-o',output);assert output.read_bytes()==original
    # 24-bit BMP conversion, including per-row padding.
    rgb=bytearray(b[:54]);rgbstride=(w*3+3)&~3
    struct.pack_into('<I',rgb,2,54+rgbstride*h);struct.pack_into('<I',rgb,10,54)
    struct.pack_into('<H',rgb,28,24);struct.pack_into('<I',rgb,34,rgbstride*h)
    struct.pack_into('<II',rgb,46,0,0)
    table=[bytes([i,i,i]) for i in range(256)]
    for y in range(h):
        rgb.extend(b''.join(table[v] for v in b[off+y*stride:off+y*stride+w]))
        rgb.extend(bytes(rgbstride-w*3))
    rgbfile=root/'rgb.bmp';rgbfile.write_bytes(rgb)
    run('--decode','-i',rgbfile,'-o',output);assert output.read_bytes()==original
    # A stripe faded to the black/white threshold wipes 8 dot rows, 32 bytes, of
    # every block it crosses. That is past plain ECC, which locates 16 bad bytes,
    # and within reach of erasure decoding, which is told where 32 of them are.
    rnd=random.Random(1);faded=bytearray(b)
    for y in range(200,224):
        row=off+(h-1-y)*stride
        faded[row:row+w]=bytes(min(255,max(0,int(rnd.gauss(128,20)))) for _ in range(w))
    fadedfile=root/'faded.bmp';fadedfile.write_bytes(faded)
    run('--decode','-i',fadedfile,'-o',output);assert output.read_bytes()==original
    # Complementary damage: each loses many data blocks, together they restore the file.
    damaged=[]
    for n,(left,right) in enumerate(((w//2+140,w),(0,w//2-140))):
        d=bytearray(b)
        for y in range(h): d[off+y*stride+left:off+y*stride+right]=b'\xff'*(right-left)
        path=root/f'damage{n}.bmp';path.write_bytes(d);damaged.append(path)
        run('--decode','-i',path,'-o',root/f'fail{n}',code=1)
        # A partial restore says so beside its digest: its gaps are zeros, so
        # it cannot match the sheet and only tells two attempts apart.
        hurt=run('--decode','--force','-i',path,'-o',root/f'partial{n}.rar',code=2)
        assert 'of the damaged output' in hurt.stdout,hurt.stdout
        part=root/f'partial{n}.rar';assert part.exists()
        data=part.read_bytes();assert len(data)==len(original)
        text=Path(str(part)+'.map').read_text()
        ranges=[tuple(map(int,line.split())) for line in text.splitlines() if line and line[0].isdigit()]
        assert ranges
        expected=bytearray(original)
        for start,end in ranges: expected[start:end]=bytes(end-start)
        assert data==expected  # Every readable byte stays at its original offset.
        assert not Path(str(part)+'.partial').exists()
        assert not Path(str(part)+'.raw.partial').exists()
    rotated(damaged[1],turn)
    run('--decode','-i',damaged[0],'-i',turn,'-o',output);assert output.read_bytes()==original
    run('--decode','-o',output,damaged[0],turn);assert output.read_bytes()==original
    # Invalid input must fail normally, but --force continues to later scans.
    broken=root/'invalid.bmp';broken.write_bytes(b'BM')
    run('--decode','-i',broken,'-i',page,'-o',output,code=1)
    run('--decode','--force','-i',broken,'-i',page,'-o',output);assert output.read_bytes()==original
    truncated=root/'truncated.bmp';truncated.write_bytes(b[:-stride*130])
    run('--decode','-i',truncated,'-o',output,code=1)
    run('--decode','--force','-i',truncated,'-i',page,'-o',output);assert output.read_bytes()==original
    malformed=bytearray(b);struct.pack_into('<I',malformed,46,257);broken.write_bytes(malformed)
    run('--decode','--force','-i',broken,'-o',output,code=1)
    malformed=bytearray(b);struct.pack_into('<I',malformed,10,0xffffffff);broken.write_bytes(malformed)
    run('--decode','--force','-i',broken,'-o',output,code=1)
    digest=hashlib.sha256(original).hexdigest()
    run('--encode','-i',source,'-o',page,'--dpi',100)
    # The digest of what was written is printed whether or not there is
    # anything to compare it against: the encoder printed it, --header puts it
    # on the sheet, and the file's own checksum is only 16 bits.
    plain=run('--decode','-i',page,'-o',output)
    assert ('SHA-256 '+digest) in plain.stdout,plain.stdout
    # And the page carries that digest itself, so the check needs nothing kept
    # on the side. It rides in the last 32 bytes of the stored data, which is
    # why the sheet holds one more block than the file alone would need.
    assert 'matching the digest the page carries' in plain.stdout,plain.stdout
    got=run('--decode','-i',page,'-o',output,'--expect',digest.upper())
    assert 'matches --expect' in got.stdout and output.read_bytes()==original
    bad=run('--decode','-i',page,'-o',output,'--expect','f'*64,code=1)
    assert 'HASH MISMATCH' in bad.stdout and digest in bad.stderr
    assert output.read_bytes()==original  # the file is still written
    assert '--expect said '+'f'*64 in Path(str(output)+'.map').read_text()
    for opts in [('--expect','abc'),('--expect','g'+'f'*63),('--expect',digest+'0')]:
        run('--decode','-i',page,'-o',output,*opts,code=1)
    run('--encode','-i',source,'-o',page,'--expect',digest,code=1)
    # Full sheets, presets, orientation and custom dimensions.
    for opts,size in [(['--paper','Letter'],(2550,3300)),(['--paper','a3'],(3508,4961)),(['--paper','A6'],(1240,1748)),(['--paper','Legal'],(2550,4200)),(['--paper','Tabloid'],(3300,5100)),(['--paper-size','8.5x11in'],(2550,3300)),(['--paper','A5','--landscape'],(2480,1748)),(['--paper-size','160x200mm'],(1890,2362))]:
        run('--encode','-i',source,'-o',page,'--dpi',100,*opts)
        assert bmp(page)[1:3]==size
        run('--decode','-i',page,'-o',output);assert output.read_bytes()==original
    run('--encode','-i',source,'-o',page,'--dpi',100,'--border','--margin-left','15mm')
    run('--decode','-i',page,'-o',output);assert output.read_bytes()==original
    # Header and footer: text lands in the two reserved bands, the margins stay
    # clear, the data still decodes and the printed digest matches the input.
    head=run('--encode','-i',source,'-o',page,'--dpi',100,'--header')
    assert hashlib.sha256(original).hexdigest() in head.stdout
    b,w,h,off,stride=bmp(page)
    assert (w,h)==(2480,3508)
    def inked(y0,y1): return any(b[off+(h-1-y)*stride+x]<255 for y in range(y0,y1) for x in range(w))
    # Text starts inside the reserved top band and the grid only below it, so a
    # white gap separates the two; a page without a header has grid dots there.
    assert inked(118,168) and not inked(168,190)
    # Gray footer follows the actual grid, not the bottom margin of the sheet.
    gridrows=[];textrows=[]
    for y in range(h):
        row=b[off+(h-1-y)*stride:off+(h-1-y)*stride+w]
        if any(v<128 for v in row): gridrows.append(y)
        if 128 in row: textrows.append(y)
    footer=[y for y in textrows if y>max(gridrows)]
    assert footer and 0<min(footer)-max(gridrows)<50
    assert max(footer)-max(gridrows)<=75  # 25 px raster padding + 50 px text band
    assert not inked(max(footer)+1,h)
    assert not inked(0,118) and not inked(h-118,h)
    run('--decode','-i',page,'-o',output);assert output.read_bytes()==original
    # Sparse sheets used to fail depending on paper size and orientation: black
    # glyph edges outshone the dots and the raster search collapsed onto the
    # text band. Gray text and a footer under the grid fixed all fourteen.
    for paper in ['A4','Letter','A5','A3','A6','Legal','Tabloid']:
        headerpage=root/('header-'+paper+'.bmp')
        run('--encode','-i',source,'-o',headerpage,'--dpi',100,'--header','--paper',paper)
        for scan in [headerpage,turn]:
            if scan==turn: rotated(headerpage,turn)
            run('--decode','-i',scan,'-o',output,'--expect',digest)
            assert output.read_bytes()==original
    # 24 pixels per dot puts an 840-pixel block past the 1024-pixel search
    # window: no grid was found until the decoder learned to halve the scan.
    oversampled=root/'oversampled.bmp';small=root/'small.bin';small.write_bytes(original[:256])
    run('--encode','-i',small,'-o',oversampled,'--paper-size','120x120mm','--margin','5mm','--dpi',50,'--image-dpi',1200)
    p=run('--decode','-i',oversampled,'-o',output)
    assert output.read_bytes()==original[:256] and 'Retrying at 1/2 resolution' in p.stdout,p.stdout
    oversampled.unlink()
    # A curved sheet: the local step drifts by up to 15% down the page, past the
    # tolerance of one global step. 59 of 334 blocks were lost until a page left
    # incomplete got a second pass over a rectified copy of itself.
    curved=root/'curved.bmp';bigger=root/'bigger.bin';bigger.write_bytes((original*8)[:30000])
    run('--encode','-i',bigger,'-o',curved,'--dpi',100)
    b,w,h,off,stride=bmp(curved);pixels=bytes(b[off:off+stride*h])
    for y in range(h):
        t=y/h;sy=min(max(int(y+0.15*h*(t*t-t)+.5),0),h-1)
        b[off+y*stride:off+(y+1)*stride]=pixels[sy*stride:(sy+1)*stride]
    curved.write_bytes(b)
    p=run('--decode','-i',curved,'-o',output)
    assert output.read_bytes()==bigger.read_bytes() and 'Retrying on a rectified grid' in p.stdout,p.stdout
    # The same sheet with a corner torn off passes for a photo taken at an angle.
    # Undoing that perspective bent the grid, and the scan itself was never
    # rectified: 329 of 334 blocks.
    torn=root/'torn.bmp';hurt=bytearray(b)
    for y in range(h//4):
        n=int(w*.4)*(h//4-y)//(h//4);row=off+(h-1-y)*stride
        hurt[row:row+n]=b'\xff'*n
    torn.write_bytes(hurt)
    p=run('--decode','-i',torn,'-o',output)
    assert output.read_bytes()==bigger.read_bytes() and 'Retrying with the perspective undone' in p.stdout,p.stdout
    torn.unlink()
    # An A6 copy of the same file next to it, in either order: a scan added must
    # never cost blocks. The other page size used to pass every page for complete.
    run('--encode','-i',bigger,'-o',root/'a6copy.bmp','--paper','A6','--dpi',100)
    for scans in [(root/'a6copy_0001.bmp',curved),(curved,root/'a6copy_0001.bmp')]:
        run('--decode','-o',output,*scans);assert output.read_bytes()==bigger.read_bytes()
    curved.unlink()
    # A photo taken at an angle: the grid is a trapezoid, one end 10% narrower.
    # Half the blocks were lost until an incomplete page got a pass with the
    # perspective undone.
    trapezoid=root/'trapezoid.bmp';medium=root/'medium.bin';medium.write_bytes((original*3)[:9000])
    run('--encode','-i',medium,'-o',trapezoid,'--dpi',100,'--paper-size','120x160mm','--margin','10mm')
    b,w,h,off,stride=bmp(trapezoid);pixels=bytes(b[off:off+stride*h])
    for y in range(h):
        s=1-0.1*y/h;row=pixels[y*stride:y*stride+w]
        b[off+y*stride:off+y*stride+w]=bytes(row[i] if 0<=i<w else 255 for i in (int(w/2+(x-w/2)/s) for x in range(w)))
    trapezoid.write_bytes(b)
    p=run('--decode','-i',trapezoid,'-o',output)
    assert output.read_bytes()==medium.read_bytes() and 'Retrying with the perspective undone' in p.stdout,p.stdout
    trapezoid.unlink()
    # Dense first page plus a short last page, with and without recovery groups.
    headerdata=root/'header-data.bin';headerdata.write_bytes((bytes(range(256))*220)[:56000])
    for redundancy in [0,5]:
        stem='header-multi-'+str(redundancy)
        run('--encode','-i',headerdata,'-o',root/(stem+'.bmp'),'--dpi',100,'--header','-r',redundancy)
        headerpages=sorted(root.glob(stem+'_*.bmp'));assert len(headerpages)==2
        run('--decode','-o',output,*headerpages)
        assert output.read_bytes()==headerdata.read_bytes()
        turnedpages=[]
        for index,scan in enumerate(headerpages):
            turnedpage=root/(stem+'-turned-'+str(index)+'.bmp')
            rotated(scan,turnedpage);turnedpages.append(turnedpage)
        run('--decode','-o',output,*turnedpages)
        assert output.read_bytes()==headerdata.read_bytes()
    for opts in [('--dpi','abc'),('--dpi','200x'),('--pages','-1'),('--paper','Unknown'),('--margin','nan'),('--paper-size','1x1mm'),('--margin','500mm'),('--image-dpi','100')]:
        run('--encode','-i',source,'-o',page,*opts,code=1)
    # Multiple sheets preserve size, repeat scans do not discard accumulated blocks.
    source.write_bytes(bytes(range(256))*320)
    run('--encode','-i',source,'-o',root/'multi.bmp','--dpi',100)
    pages=sorted(root.glob('multi_*.bmp'));assert len(pages)>1
    assert all(bmp(p)[1:3]==(2480,3508) for p in pages)
    run('--decode','-i',root/'multi.bmp','-p',len(pages),'-o',output)
    assert output.read_bytes()==source.read_bytes()
    run('--decode','-o',output,*reversed(pages),pages[0]);assert output.read_bytes()==source.read_bytes()
    # Regression: with -r 5 and no header, 44100 bytes on A4 at 100 DPI fills
    # page one exactly; the 16-byte padding needs a second page for the last
    # block. Both are named, because the boundary is what is being measured.
    edge=root/'edge.bin';edge.write_bytes((bytes(range(256))*173)[:44100])
    run('--encode','-i',edge,'-o',root/'edge.bmp','--dpi',100,'-r',5,'--no-header')
    edgepages=sorted(root.glob('edge_*.bmp'));assert len(edgepages)==2
    run('--decode','-o',output,*edgepages);assert output.read_bytes()==edge.read_bytes()
    # A basename without an extension means .bmp to both commands.
    run('--encode','-i',edge,'-o',root/'bare','--dpi',100)
    run('--decode','-i',root/'bare','-p',2,'-o',output);assert output.read_bytes()==edge.read_bytes()
    # Page two holds nothing but padding and the digest. Without it every byte of
    # the file is still here: a complete restore, with the checks named as skipped.
    run('--decode','-o',output,edgepages[0]);assert output.read_bytes()==edge.read_bytes()
    text=Path(str(output)+'.map').read_text()
    assert 'Status: COMPLETE' in text and 'File checksum: not checked' in text,text
    # A map that cannot be created must not cost the previous result, nor leave
    # a new file without its map.
    kept=root/'kept';kept.write_text('previous result');(root/'kept.map').mkdir();(root/'fresh.map').mkdir()
    run('--decode','-i',edgepages[0],'-o',kept,code=1);assert kept.read_text()=='previous result'
    run('--decode','-i',edgepages[0],'-o',root/'fresh',code=1);assert not (root/'fresh').exists()
    # No output lands on an input: not a numbered page, not under another
    # spelling of the path, not a PDF, and not a restored file on its own scan.
    for name,out in [('snap_0001.bmp','snap.bmp'),('snap_0002.bmp','snap.bmp'),('own.pdf','sub/../own.pdf')]:
        (root/'sub').mkdir(exist_ok=True)
        victim=root/name;victim.write_bytes(edge.read_bytes())
        p=run('--encode','-i',victim,'-o',str(root)+'/'+out,'--dpi',100,code=1)
        assert 'overwrite the input' in p.stderr and victim.read_bytes()==edge.read_bytes(),(name,p.stderr)
        victim.unlink()
    scan=edgepages[1].read_bytes()
    run('--decode','--force','-o',edgepages[1],*edgepages,code=1)
    run('--decode','-i',root/'edge.bmp','-p',2,'-o',edgepages[1],code=1)
    assert edgepages[1].read_bytes()==scan
    other=root/'other.bin';other.write_bytes(bytes(range(255,-1,-1))*320)
    run('--encode','-i',other,'-o',root/'other.bmp','--dpi',100)
    run('--decode','--force','-o',output,pages[0],root/'other_0001.bmp',code=1)
    # --quality-map draws one character per block. It is the first thing to
    # look at when a scan fails: a band of dots means the raster was lost
    # there, hashes scattered over the sheet mean the dots themselves are
    # unreadable - two different causes needing two different fixes.
    def blockmap(scan,code=0):
        got=run('--decode','--quality-map','-i',scan,'-o',output,code=code)
        rows=[l for l in got.stdout.splitlines()
              if len(l)>10 and set(l)<=set('.#+0123456789')]
        assert rows and len(set(map(len,rows)))==1,got.stdout
        return rows
    clean=blockmap(page)
    assert any('0' in row for row in clean)
    assert output.read_bytes()==original
    # Wiping a band of the scan must show up as whole rows of dots: the raster
    # is gone there, so those blocks are never located in the first place.
    b,w,h,off,stride=bmp(page)
    hole=bytearray(b)
    for y in range(h-420,h-315):       # One block row; the bitmap is bottom-up.
        hole[off+y*stride:off+y*stride+w]=bytes([255])*w
    holed=root/'holed.bmp';holed.write_bytes(hole)
    blank=lambda rows:sum(set(row)=={'.'} for row in rows)
    assert blank(blockmap(holed,code=1))>blank(clean)
    # The sheet carries its own ruler. A dot is printed a known fraction of the
    # cell and ink on paper only spreads, so a dot measuring NARROWER than it
    # was printed means the scan squared off its edges - sharpening or the
    # scanner's own contrast - and threw away the partial pixels the decoder
    # reads. At --dpi 100 the printer rounds a dot to whole pixels of a 3 px
    # cell, so -s 50 lands on 2 px and a digital page must read exactly 67%.
    def dotwidth(scan,*opts):
        got=run('--decode','--quality-map','-i',scan,'-o',output,*opts)
        said=[l for l in got.stdout.splitlines() if l.startswith('Dot measures')]
        assert said,got.stdout
        return said
    tiny=root/'tiny.bin';tiny.write_bytes(original)
    rule=root/'rule.bmp'
    run('--encode','-i',tiny,'-o',rule,'--dpi',100,'-s',50)
    assert '67% of the cell' in dotwidth(rule)[0]
    # Told the page was printed with dots half again as wide as it really was,
    # the ruler must speak up on its own, without --quality-map: that is the
    # shape of a scan that came back with its edges cut.
    assert len(dotwidth(rule,'-s',100))==2
    assert 'only spreads' in dotwidth(rule,'-s',100)[1]
    run('--encode','-i',tiny,'-o',rule,'--dpi',100,'-s',100)
    assert '100% of the cell' in dotwidth(rule)[0]
    assert len(dotwidth(rule,'-s',100))==1
    # The page carries the name of the file it holds, and the decoder says so.
    # Without it a sheet of unknown provenance restores into whatever -o was
    # called and its type is left to be guessed at. Said once per file, not
    # once per page, and said whether or not -o was given.
    named=root/'label.dat';named.write_bytes(original)
    run('--encode','-i',named,'-o',rule,'--dpi',100)
    got=run('--decode','-i',rule,'-o',output)
    assert [l for l in got.stdout.splitlines()
            if l=='Page label: label.dat'],got.stdout
    got=run('--decode','-o',output,*pages)      # several sheets of one file
    assert sum(l.startswith('Page label:') for l in got.stdout.splitlines())==1
    # Without -o the file is restored under the name the page carries, in the
    # current directory. The name comes off a scanned sheet, so it is never
    # allowed to overwrite: a restore run in the wrong place would otherwise eat
    # whatever happened to share it.
    here=root/'restore';here.mkdir()
    got=run('--decode','-i',rule,cwd=here)
    assert (here/'label.dat').read_bytes()==original
    assert (here/'label.dat.map').exists()

    assert 'Saved label.dat' in got.stdout,got.stdout
    again=run('--decode','-i',rule,cwd=here,code=1)
    assert again.stderr.startswith('label.dat is already here'),again.stderr
    assert (here/'label.dat').read_bytes()==original
    # The map is a file in the current directory too, and it used to be opened
    # with plain "w": a restore could silently eat one and still exit 0. Both
    # names are now created exclusively, and the data file this run did create
    # is taken back, so the advice in the message stays possible to follow.
    stale=root/'restore-map';stale.mkdir()
    (stale/'label.dat.map').write_text('valuable existing file')
    blocked=run('--decode','-i',rule,cwd=stale,code=1)
    assert blocked.stderr.startswith('label.dat.map is already here'),blocked.stderr
    assert (stale/'label.dat.map').read_text()=='valuable existing file'
    assert not (stale/'label.dat').exists()
    # -o still wins and still overwrites the path the caller named.
    run('--decode','-i',rule,'-o',output);assert output.read_bytes()==original
    run('--decode','-i',rule,'-o',output);assert output.read_bytes()==original
    # A stack of sheets can hold several files. Each carries its own name, so
    # they no longer have to be sorted by hand and fed in one run at a time.
    # -o is the thing that cannot be shared, since it names one path, and so is
    # --expect, since it names one digest.
    second=root/'second.bin';second.write_bytes(bytes(range(200))*3)
    sheet2=root/'second.bmp'
    run('--encode','-i',second,'-o',sheet2,'--dpi',100)
    both=root/'both';both.mkdir()
    got=run('--decode',rule,sheet2,cwd=both)
    assert (both/'label.dat').read_bytes()==original
    assert (both/'second.bin').read_bytes()==second.read_bytes()
    # Said once when the page is read and once over the file's own summary, so a
    # stack of several cannot leave you guessing which count belongs to which.
    assert got.stdout.count('Page label: label.dat')==2,got.stdout
    denied=run('--decode','-o',output,rule,sheet2,code=1)
    assert 'names one path' in denied.stderr,denied.stderr
    denied=run('--decode','--expect',digest,rule,sheet2,code=1)
    assert 'one digest' in denied.stderr,denied.stderr
    # Six files used to be one too many, and with --force the sixth was left out
    # with exit status 0.
    stack=root/'stack';stack.mkdir();sheets=[]
    for i in range(6):
        item=root/f'item{i}.dat';item.write_bytes(original[:256+i]);sheets.append(root/f'item{i}.bmp')
        run('--encode','-i',item,'-o',sheets[-1],'--dpi',100,'--paper-size','100x100mm')
    run('--decode',*sheets,cwd=stack)
    for i in range(6): assert (stack/f'item{i}.dat').read_bytes()==original[:256+i]
    # A second copy printed from the same bytes under another date is the same file.
    os.utime(root/'item0.dat',(1700000000,1700000000))
    run('--encode','-i',root/'item0.dat','-o',sheets[1],'--dpi',100,'--paper-size','100x100mm')
    run('--decode','-o',output,*sheets[:2]);assert output.read_bytes()==original[:256]
    # Read-only and hidden are not restored: the next restore to that path failed.
    if os.name=='nt':
        import ctypes
        setattributes=ctypes.windll.kernel32.SetFileAttributesW
        assert setattributes(str(root/'item0.dat'),3)
        run('--encode','-i',root/'item0.dat','-o',sheets[0],'--dpi',100,'--paper-size','100x100mm')
        setattributes(str(root/'item0.dat'),128)
        for _ in range(2): run('--decode','-i',sheets[0],'-o',root/'twice')
        assert (root/'twice').read_bytes()==original[:256]
    # -r 0 lays the page out with no recovery blocks at all: labels spread over
    # the sheet and data everywhere else. It is the same format - a data block's
    # address has always carried zero in its top nibble - so the decoder needs
    # nothing new, it simply never has a group to repair.
    big=root/'norec.bin';big.write_bytes(bytes(range(256))*700)
    run('--encode','-i',big,'-o',root/'norec.bmp','--dpi',100,'-r',0)
    none=sorted(root.glob('norec_*.bmp'))
    run('--encode','-i',big,'-o',root/'withrec.bmp','--dpi',100,'-r',5)
    five=sorted(root.glob('withrec_*.bmp'))
    # Nothing is spent on parity, so the same bytes need fewer sheets.
    assert len(none)<len(five),(len(none),len(five))
    got=run('--decode','-o',output,*none)
    assert output.read_bytes()==big.read_bytes()
    assert '0 repaired' in got.stdout,got.stdout
    # A page carries several labels, so losing the first one does not cost the
    # page: wipe the corner where it sits and the page still names its file.
    b,w,h,off,stride=bmp(none[0])
    hurt=bytearray(b)
    for y in range(h-300,h):            # the bitmap is bottom-up
        hurt[off+y*stride:off+y*stride+900]=b'\xff'*900
    wiped=root/'norec_wiped.bmp';wiped.write_bytes(hurt)
    got=run('--decode','--force','-i',wiped,'-o',output,code=2)
    assert 'Page label: norec.bin' in got.stdout,got.stdout
    # 1 would be one recovery block per data block, which is a second copy of
    # the sheet and not what anyone means by redundancy.
    run('--encode','-i',big,'-o',root/'one.bmp','--dpi',100,'-r',1,code=1)
    # -o *.pdf puts every sheet into one PDF of 1-bit stencils: the dots are
    # the bitmap's pixels, RunLength coded, on a page exactly the paper size.
    run('--encode','-i',big,'-o',root/'norec.PDF','--dpi',100,'-r',0)
    doc=(root/'norec.PDF').read_bytes()
    assert b'/Count %d '%len(none) in doc and b'/MediaBox [0 0 595.2756 841.8898]' in doc
    xref=int(doc[doc.rindex(b'startxref')+9:].split()[0])
    offsets=[int(e[:10]) for e in doc[xref:].split(b'\n')[3:3+2+4*len(none)]]
    assert all(doc.startswith(b'%d 0 obj'%k,o) for k,o in enumerate(offsets,1))
    def unrle(s):
        out=bytearray();i=0
        while s[i]!=128:
            n=s[i]
            if n<128: out+=s[i+1:i+2+n];i+=2+n
            else: out+=s[i+1:i+2]*(257-n);i+=2
        return bytes(out)
    import re
    streams=[m for m in re.finditer(rb'/ImageMask true .*?/Length (\d+) >>\nstream\n',doc)]
    assert len(streams)==2*len(none)
    ink=bytes(0x30 if v<100 else 0x31 for v in range(256))
    for sheet,m in zip(none,streams[::2]):
        b,w,h,off,stride=bmp(sheet);pad=b'1'*(-w%8)
        want=b''.join(int(b[off+y*stride:off+y*stride+w].translate(ink)+pad,2).to_bytes((w+7)//8,'big')
            for y in reversed(range(h)))
        assert unrle(doc[m.end():m.end()+int(m[1])])==want,sheet
print('All CLI checks passed')

