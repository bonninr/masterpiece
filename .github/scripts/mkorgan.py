# mkorgan.py <folder>: a made-up organ with two console pages, "Left jamb" and "Right jamb", four stops on each.
# Every knob has two colours of its own, out and in, so a script finds it on the screen.
import math, os, struct, sys
root = sys.argv[1]; defs = os.path.join(root, 'OrganDefinitions'); pkg = os.path.join(root, 'OrganInstallationPackages', '000001')
os.makedirs(defs, exist_ok=True); os.makedirs(pkg, exist_ok=True)
def bmp(name, w, h, rgb):
    row = bytes((rgb[2], rgb[1], rgb[0])) * w; row += b'\0' * (-len(row) % 4); data = row * h
    with open(os.path.join(pkg, name), 'wb') as f:
        f.write(struct.pack('<2sIHHI', b'BM', 54 + len(data), 0, 0, 54) + struct.pack('<IiiHHIIiiII', 40, w, h, 1, 24, 0, len(data), 2835, 2835, 0, 0) + data)
def wav(name, hz):
    n = 48000; pcm = b''.join(struct.pack('<h', int(6000 * math.sin(2 * math.pi * hz * i / 48000))) for i in range(n))
    smpl = struct.pack('<9I', 0, 0, 20833, 60, 0, 0, 0, 1, 0) + struct.pack('<6I', 0, 0, 1000, 47000, 0, 0)
    body = b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 48000, 96000, 2, 16) + b'smpl' + struct.pack('<I', len(smpl)) + smpl + b'data' + struct.pack('<I', len(pcm)) + pcm
    with open(os.path.join(pkg, name), 'wb') as f: f.write(b'RIFF' + struct.pack('<I', len(body)) + body)
def out_colour(i): return (210, 20 + 10 * i, 30)
def in_colour(i): return (20, 200, 30 + 10 * i)
W, H, KNOB = 900, 420, 110
for p in (1, 2): bmp('page%d.bmp' % p, W, H, (40, 44, 60) if p == 1 else (60, 44, 40))
NOTES = (36, 48, 60, 72, 84)
for n in NOTES: wav('%03d.wav' % n, 440 * 2 ** ((n - 69) / 12))
for i in range(8): bmp('out%d.bmp' % i, KNOB, KNOB, out_colour(i)); bmp('in%d.bmp' % i, KNOB, KNOB, in_colour(i))
T = {}
def row(table, **f): T.setdefault(table, []).append(f)
row('_General', Identification_UniqueOrganID=4711, Identification_Name='Two Screens', Control_OrganVersion='1.0', AudioEngine_BasePitchHz=440)
row('RequiredInstallationPackage', InstallationPackageID=1, Name='Two Screens')
row('Keyboard', KeyboardID=701, Name='Manual', KeyGen_NumberOfKeys=61, KeyGen_MIDINoteNumberOfFirstKey=36, Hint_PrimaryAssociatedDivisionID=801)
row('Division', DivisionID=801, Name='Great')
row('KeyAction', SourceKeyboardID=701, DestIsKeyboardNotDivision='N', DestDivisionID=801, ActionTypeCode=1, ActionEffectCode=1, MIDINoteNumOfFirstSourceKey=36, NumberOfKeys=61)
for k, n in enumerate(NOTES): row('Sample', SampleID=101 + k, InstallationPackageID=1, SampleFilename='%03d.wav' % n, Pitch_SpecificationMethodCode=1, Pitch_ExactSamplePitch=440 * 2 ** ((n - 69) / 12))
for p, name in ((1, 'Left jamb'), (2, 'Right jamb')):
    row('DisplayPage', PageID=p, Name=name)
    row('ImageSet', ImageSetID=p, Name='Page %d' % p, InstallationPackageID=1, ImageWidthPixels=W, ImageHeightPixels=H)
    row('ImageSetElement', ImageSetID=p, ImageIndexWithinSet=1, Name='Page', BitmapFilename='page%d.bmp' % p)
    row('ImageSetInstance', ImageSetInstanceID=p, Name='Page', ImageSetID=p, DefaultImageIndexWithinSet=1, DisplayPageID=p, ScreenLayerNumber=1, LeftXPosPixels=0, TopYPosPixels=0)
pipe = 1000
for i in range(8):
    name = ('Principal 8', 'Gedackt 8', 'Octave 4', 'Mixture', 'Bourdon 16', 'Flute 4', 'Quint 3', 'Trumpet 8')[i]
    row('Rank', RankID=201 + i, Name=name)
    for k, n in enumerate(NOTES):
        pipe += 1
        row('Pipe_SoundEngine01', PipeID=pipe, RankID=201 + i, NormalMIDINoteNumber=n)
        row('Pipe_SoundEngine01_Layer', LayerID=pipe, PipeID=pipe)
        row('Pipe_SoundEngine01_AttackSample', UniqueID=pipe, LayerID=pipe, SampleID=101 + k)
    row('Stop', StopID=901 + i, Name=name, DivisionID=801, ControllingSwitchID=1101 + i)
    row('StopRank', StopID=901 + i, RankID=201 + i, MIDINoteNumOfFirstMappedDivisionInputNode=36, NumberOfMappedDivisionInputNodes=61)
    row('Switch', SwitchID=1101 + i, Name=name, Latching='Y', Disp_ImageSetInstanceID=20 + i, Disp_ImageSetIndexEngaged=2, Disp_ImageSetIndexDisengaged=1)
    row('ImageSet', ImageSetID=10 + i, Name='Knob %d' % i, InstallationPackageID=1, ImageWidthPixels=KNOB, ImageHeightPixels=KNOB)
    for j, f in ((1, 'out'), (2, 'in')): row('ImageSetElement', ImageSetID=10 + i, ImageIndexWithinSet=j, Name=f, BitmapFilename='%s%d.bmp' % (f, i))
    row('ImageSetInstance', ImageSetInstanceID=20 + i, Name=name, ImageSetID=10 + i, DefaultImageIndexWithinSet=1, DisplayPageID=1 if i < 4 else 2, ScreenLayerNumber=5, LeftXPosPixels=60 + 210 * (i % 4), TopYPosPixels=150)
with open(os.path.join(defs, 'TwoScreens.Organ_Hauptwerk_xml'), 'w', encoding='utf-8', newline='\n') as f:
    f.write('<?xml version="1.0" encoding="UTF-8"?>\n<Hauptwerk FileFormat="Organ" FileFormatVersion="5.00">\n')
    for table, rows in T.items():
        f.write('<ObjectList ObjectType="%s">\n' % table)
        for r in rows: f.write('<%s>%s</%s>\n' % (table, ''.join('<%s>%s</%s>' % (k, v, k) for k, v in r.items()), table))
        f.write('</ObjectList>\n')
    f.write('</Hauptwerk>\n')
print('made', root)
