"""One bounded real-output comparison. No Windows/physical camera claims."""
from pathlib import Path
import subprocess as sp
import sys
import tempfile
from c545d_prefix_sr_graph_ci import root, worker, digest, extract, verify
from c545d_video_fault_readback_ci import read_video

def build(directory):
    common = sp.check_output([sys.executable, root / 'c545d_first_push_sr_extract_ci.py'],
                             text=True).split('static GstSample *sample_at(')[0]
    source = worker.read_text()
    types = extract(source, '/* Numeric provenance', '/* Finite fixture: rejoin the latest')
    prefix = (root / 'c545d_prefix_sr_graph_ci.c').read_text()
    make_row = prefix.split('int main(')[0]
    setup = extract(prefix, '  SrState states[2]', '  PartialSrWitness prefix_keys').replace('argv[3]', 'argv[4]')
    drain = extract(prefix, '  for(;;){\n    GstMessage *m=gst_bus_timed_pop', '  printf("denied')
    body = (root / 'c545d_active_prefix_graph_ci.c').read_text()
    c = directory / 'active.c'
    c.write_text(common + types + make_row + body.replace('/* SETUP */', setup).replace('/* EOS AUDIT */', drain))
    exe = directory / 'active'
    flags = sp.check_output(['pkg-config','--cflags','--libs','gstreamer-app-1.0',
                             'gstreamer-rtp-1.0','gio-2.0','gstreamer-video-1.0'], text=True).split()
    sp.run(['gcc','-std=c11','-O2','-I',root,c,*flags,'-lm','-o',exe],check=True)
    return exe

def main(directory):
    exe=build(directory)
    cases=[(1,k,old) for k in (3,4,5) for old in (1,0)]+[(0,5,0),(2,5,0),(3,3,0),(4,3,0),(5,3,0)]
    hashes={}
    failures=[]
    for mode,cut,legacy in cases:
        label=f'{mode}-{cut}-{legacy}'
        path=directory/(label+'.mp4')
        try:
            assert not path.exists()
            log=sp.check_output([exe,str(mode),str(cut),str(legacy),path],text=True,timeout=25)
            print(label,log,flush=True)
            denied=int(not legacy and mode in (1,3,4,5))
            n=cut+1-denied
            ids=[list(range(11,11+(n+1)//3)),list(range(11,11+n//3)),list(range(41,41+(n+2)//3))]
            assert f'denied={denied} accepted={n}' in log
            hashes[path]=digest(path)
            frames=read_video(path)
            # No unreadable ID or unexpected frame identity may be counted as success.
            assert frames and all(None not in row for row in frames),frames
            assert [set(row[k] for row in frames) for k in (0,1)]==[set(v) for v in ids[:2]],(frames,ids)
            assert verify(path,ids)
            print('PASS',label,hashes[path],flush=True)
        except (AssertionError,ValueError,sp.SubprocessError,OSError) as e:
            print('INCOMPLETE_OR_FAIL',label,repr(e),flush=True)
            failures.append(label)
        assert all(digest(p)==h for p,h in hashes.items())
    print('cases',len(cases),'failures',failures,flush=True)
    assert not failures,failures

if __name__=='__main__':
    with tempfile.TemporaryDirectory(prefix='active-prefix-') as tmp:
        main(Path(tmp))
