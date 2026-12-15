"""Run with python test_manager.py path/to/ChordDatasetManager."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave

exe = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    src = root / 'loops á'
    src.mkdir()
    # PPQ 96. Two beats at 120 and 60 BPM, channel 10 percussion,
    # running status and two instances of the same input.
    track = bytes.fromhex('00 ff 51 03 07 a1 20 00 99 24 60 00 90 3c 60 '
                          '60 3c 00 00 ff 51 03 0f 42 40 00 90 40 64 '
                          '60 80 40 00 00 89 24 00 00 ff 2f 00')
    data = struct.pack('>4sIHHH4sI', b'MThd',6,0,1,96,b'MTrk',len(track)) + track
    for name in ['a.mid','b.MIDI']:
        (src/name).write_bytes(data)
    with wave.open(str(src/'test.wav'),'wb') as w:
        w.setparams((1,2,8000,0,'NONE',''))
        w.writeframes(bytes(16000))
    def run(folder, variants, code):
        dest = src/folder
        r = subprocess.run([exe,src,src,dest,str(variants),'1'],timeout=60)
        assert r.returncode==code
        path, = dest.glob('CE-Dataset-*')
        report = (path/'resumen.json').read_text()
        assert str(root) not in report and 'loops' not in report
        summary = json.loads(report)
        assert summary['wav']==summary['silenciosos']==summary['midi_unicos']==summary['duplicados']==1
        assert summary['notas']==2 and summary['pares']==variants
        return path,summary
    path,stats=run('generated',3,0)
    assert stats['evaluados_dsp_high']==3
    rows=[json.loads(line) for line in (path/'pares.jsonl').read_text().splitlines()]
    assert len(rows)==3 and len({r['split'] for r in rows})==1
    for row in rows:
        with wave.open(str(path/row['wav'])) as w:
            assert w.getframerate()==22050 and w.getnframes()==33075
            assert any(w.readframes(500))
        ref = path/row['midi']
        assert ref.read_bytes().startswith(b'MThd')
        assert (ref.parent/'notes.csv').read_text().splitlines()[1:] == ['0,11025,60,96','11025,33075,64,100']
    assert stats['segundos_midi']==1.5 and stats['bytes_wav_por_variante']==66194
    assert sum(stats['composiciones'].values())==1
    before={f:f.stat().st_mtime_ns for f in path.rglob('*') if f.is_file()}
    def reuse(name, code, evaluation=1):
        dest=root/name
        r=subprocess.run([exe,src,path,dest,'4',str(evaluation)],timeout=60)
        assert r.returncode==code
        report,=dest.glob('CE-Dataset-*/resumen.json')
        assert not list(dest.rglob('*.wav')) and not list(dest.rglob('*.mid'))
        return json.loads(report.read_text())
    again=reuse('reuse',0)
    for k in ('pares','notas','tp','fp','fn','precision','sensibilidad','composiciones'):
        assert again[k]==stats[k]
    assert again['modos']['high_accuracy']['f1']==stats['f1_clases_de_altura']
    for name,metrics in again['modos'].items():
        if name=='high_accuracy':
            assert metrics['ataques_100ms']['referencia']==6
            assert metrics['octavas']['comparadas']>=metrics['octavas']['errores']
        else:
            assert metrics['desfase_medio_ms'] is None
            assert metrics['bajo_minimo_hasta_midi_52']['f1'] is None
    assert again['intentos_ia']==0 and again['modos']['fast']['f1'] is None
    if '--neural' in sys.argv or sys.platform!='win32':
        available='--neural' in sys.argv
        modes=reuse('modes',0 if available else 1,2)
        assert modes['intentos_ia']==3 and modes['pares_comparables']==(3 if available else 0)
        assert modes['modos']['fast']['evaluados']==3
        assert modes['modos']['high_accuracy']['f1']==again['f1_clases_de_altura']
        for name in ['ai_notes','hybrid']:
            assert modes['modos'][name]['evaluados']==(3 if available else 0)
            assert (modes['modos'][name]['f1'] is not None)==available
        if not available:
            assert modes['fallos_evaluacion']=={'modelo_ausente':3}
    assert all(f.stat().st_mtime_ns==stamp for f,stamp in before.items())
    with (path/'pares.jsonl').open('a') as manifest:
        manifest.write('{"wav":"../test.wav"}\n')
    assert reuse('unsafe',1)['errores']==1
    (src/'._a.mid').write_bytes(b'AppleDouble')
    (src/'._test.wav').write_bytes(bytes.fromhex('00051607'))
    (src/'b.MIDI').rename(src/'._valid.MIDI')
    (src/'bad.mid').write_bytes(data[:-3])
    path,stats=run('inventory',0,1)
    assert stats['auxiliares_omitidos']==2
    assert stats['errores']==1 and not list(path.rglob('*.wav'))
    assert (src/'a.mid').read_bytes()==data
    print('Dataset Manager tests passed')
