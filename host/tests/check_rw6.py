"""Exercise the Android writer on the JVM; optionally check stock ROMFS."""
import hashlib, json, os, re, struct, subprocess, tempfile, zipfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
names = re.findall(r'CARD\("([a-z0-9_]+.bin)"', (root/'host/src/cards_p65_043.inc').read_text())
assert len(set(names)) == len(names) == 17
assert all(len('/resource/app/nfccard/'+n)<48 for n in names)
if os.getenv('CANOPUS_RW6_043_OTA'):
    ota = Path(os.environ['CANOPUS_RW6_043_OTA'])
    assert hashlib.sha256(ota.read_bytes()).hexdigest() == '662aa7db5dd7ec98c4b7da0f7bec3066478ff45563c57b4cf3f16a2558cbc987'
    with zipfile.ZipFile(ota) as z:
        data = z.read('vela_resource.bin')
    p = struct.unpack_from('>I',data,data.index(b'nfccard\0')-12)[0]
    stock = set()
    while p:
        end = data.index(0,p+16)
        name = data[p+16:end].decode()
        if name.startswith(('access_card_', 'car_card_', 'bank_card_')):
            assert struct.unpack_from('<BB2xHH',data,(end+16)&~15)==(25,10,368,226)
            stock.add(name)
        p = struct.unpack_from('>I',data,p)[0]&~15
    assert stock == set(names)
    print('Stock P65 .043: 17 image headers matched')
with tempfile.TemporaryDirectory() as tmp:
    subprocess.run(['javac','-encoding','UTF-8','-d',tmp,root/'android/src/Bpack.java',root/'host/tests/Sample.java'],check=True)
    for selected in (names[:1],names):
        blob = subprocess.check_output(['java','-cp',tmp,'io.github.hcy917.cardstudio.Sample',*selected])
        magic,n = struct.unpack_from('<6sI',blob)
        assert magic == b'BPPK1\n'
        header = json.loads(blob[10:10+n]); pos = 10+n
        assert header['name']=='暮色山谷' and len(header['id'])<20
        assert [f['n'] for f in header['files']] == selected
        for f in header['files']:
            b = blob[pos:pos+f['s']]; pos += f['s']
            assert len(b)==1036+368*226 and struct.unpack_from('<BB5H',b)==(25,10,0,368,226,368,0)
            assert b[1036]==0 and b[-1]==0 and b[15]==0 and max(b[1036:])<=252
            assert b[15+4*b[1036+113*368+184]]==255
        assert pos==len(blob)
        if len(selected)==1 and os.getenv('SAMPLE_OUT'):
            Path(os.environ['SAMPLE_OUT']).write_bytes(blob)
        print('BPPK1 round trip:',len(selected),'cards')
