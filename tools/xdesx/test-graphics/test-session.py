"""Run the actual startup policy with a fake executable, in an isolated HOME."""
from pathlib import Path
import tempfile,subprocess,os
root=Path(__file__).resolve().parents[3]
s=(root/'lorie-app/src/main/assets/xdesx/session.sh').read_text()
s=s[s.index('  export XDESX_GPU_RESULT'):s.index('  exec /system/bin/app_process')]
s='set -eu\numask 077\n'+s.replace('/system/bin/timeout','timeout')+'\nprintf "%s\\n%s\\n" "$XDESX_GPU_LIMIT" "$XDESX_GPU_RESULT"\n'
with tempfile.TemporaryDirectory() as td:
 d=Path(td)
 (d/'bin').mkdir()
 probe=d/'bin/xdesx-gpu-probe'
 probe.write_text('#!/bin/sh\necho run >>count\nprintf "V1 3\\nother GPU\\nfuture driver\\n"\n')
 probe.chmod(0o700)
 env=dict(os.environ,XDESX_GPU_BUILD="v1",CLASSPATH="one.apk",XDESX_GPU_CACHE="1",XDESX_GLAMOR_SYNC="sparse")
 def check(src,limit="all"):
  p=subprocess.run(['sh','-c',s],cwd=d,env=env,capture_output=True,text=True,check=True)
  assert src in p.stderr and p.stdout.splitlines()[0]==limit,(p.stdout,p.stderr)
  if limit!='off':assert p.stdout.splitlines()[1:]==['V1 3','other GPU','future driver']
 state=d/'cache/gpu3'
 check('source=probe');check('source=cache')
 assert (d/'count').read_text().split()==['run']
 env['XDESX_GPU_BUILD']='v2'
 check('source=probe')
 env['CLASSPATH']='two.apk'
 check('source=probe')
 (state/'record').write_text('invalid\n')
 check('source=probe')
 (state/'record').write_text((state/'record').read_text().replace('V1 3','V1 1'))
 check('source=probe')
 (state/'armed').touch()
 check('previous startup incomplete','off');check('source=probe')
 (state/'limit').write_text('copy\n')
 check('source=cache','copy');check('source=probe')
 (state/'limit').write_text('off\n')
 check('source=cache','off')
 env['XDESX_GPU_CACHE']='0'
 check('source=probe');check('source=probe')
 probe.write_text('#!/bin/sh\nexit 42\n')
 check('probe failed','off')
 probe.write_text('#!/bin/sh\nexec sleep 5\n')
 check('probe failed','off')
 env['XDESX_GLAMOR_SYNC']='off'
 check('','off')
 print('PASS cache hit, OS/APK invalidation, damaged record, crash, persistent fallback, disabled, exit, timeout')
