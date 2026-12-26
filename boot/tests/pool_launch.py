"""Check generated QEMU commands without starting a VM or copying images."""
import contextlib
import io
import json
from pathlib import Path
import runpy
import sys
import tempfile
from unittest.mock import patch

runner = Path(__file__).resolve().parents[2] / 'm2/run.py'


def launch(memory, multi=False, pool=None, windows=False, hosts=True):
    with tempfile.TemporaryDirectory() as directory:
        build = Path(directory)
        out = build / 'run'
        for name in ('seed', 'disk'):
            with (build / name).open('wb') as image:
                image.truncate(67108864)
        if multi:
            (build / 'multi-vm').touch()
        if pool is not None:
            (build / 'vm-pool').write_text(pool + '\n')
        if windows:
            (build / 'windows-profile').write_text('4096\n')
        if hosts:
            (build / 'host-cpus').write_text('4\n' if pool is not None else '1\n')
        argv = [runner, build, out, '--seed', build / 'seed', '--disk', build / 'disk', '--vars', build / 'vars']
        errors = io.StringIO()
        read_text = Path.read_text
        def read(path, *args, **kwargs):
            if path.name in ('physical_package_id', 'core_id'):
                return path.parents[1].name[3:]
            return read_text(path, *args, **kwargs)
        with patch.object(Path, 'read_text', read), patch('os.sched_getaffinity', return_value=range(4)), \
                patch.object(sys, 'argv', list(map(str, argv))), patch('os.umask'), \
                patch('shutil.copyfile') as copy, patch('subprocess.Popen', side_effect=StopIteration), \
                contextlib.redirect_stderr(errors):
            try:
                runpy.run_path(str(runner), run_name='__main__')
            except StopIteration:
                assert memory is not None
            except SystemExit as exc:
                assert memory is None and exc.code == 2 and 'vm-pool' in errors.getvalue(), errors.getvalue()
                assert not out.exists()
                return
        cmd = json.loads((out / 'command.json').read_text())
        assert cmd[cmd.index('-m') + 1] == memory
        images = [call.args[1].name for call in copy.call_args_list if call.args[1].suffix == '.img']
        assert images == (['disk.img', 'disk2.img'] if multi else ['disk.img'])


launch('512M', hosts=False)
launch('1024M', True)
launch('1536M', True, '4 2 1')
launch('1536M', True, '2 2 0')
launch('6144M', True, '4 2 1', windows=True)
launch(None, False, '4 2 1')
launch(None, True, '4 2 1', hosts=False)
for invalid in ('', '4 2', '4 2 1 0', '4 x 1', '0 2 1', '2 0 1', '2 2 -1', '5 2 1'):
    launch(None, True, invalid)
print('Pool launch: memory, shared seed, optional C and invalid profiles PASS')
