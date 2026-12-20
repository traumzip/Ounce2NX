"""nvn.c's readbacks (gpu_readback_cached), built from the runtime's own source on the host, under
sanitizers."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]


def cut(name,first,last):
    """The source from the line that starts with first up to the one that starts with last."""
    text='\n'+(ROOT/name).read_text(encoding='utf-8')
    a=text.index('\n'+first)+1
    return text[a:text.index('\n'+last,a)+1]


@unittest.skipUnless(shutil.which('cc'), 'host C compiler required')
class ReadbackCached(unittest.TestCase):
    def test_a_readback_is_cached_only_after_the_gpu(self):
        part=cut('src/runtime/nvn.c','#define RB_MAX 8u','/* gpu_cached_pools (o2n/config.h). The Switch 2')
        lookup=cut('src/runtime/nvn.c','/* As o2n_nvn_gpu_to_cpu, also in pools mapped in parts',
                   '/* --- readbacks the CPU reads (gpu_readback_cached)')
        with tempfile.TemporaryDirectory() as directory:
            (Path(directory)/'readback.inc').write_text(part,encoding='utf-8')
            (Path(directory)/'lookup.inc').write_text(lookup,encoding='utf-8')
            binary=Path(directory)/'readback_cached'
            subprocess.run(['cc','-O1','-g','-Wall','-Wno-unused-function','-fsanitize=address,undefined',
                            '-fno-omit-frame-pointer','-I',directory,str(ROOT/'tests/readback_cached.c'),
                            '-o',str(binary)],check=True)
            result=subprocess.run([str(binary)],capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stdout+result.stderr)
            self.assertIn('readback passed',result.stdout)


if __name__=='__main__':unittest.main()
