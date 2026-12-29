"""Run from the extracted archive with python3 verify-data.py."""
import csv, hashlib, math, statistics as stats
from pathlib import Path
for line in Path('SHA256SUMS').read_text().splitlines():
    sha, name = line.split('  ')
    if hashlib.sha256(Path(name).read_bytes()).hexdigest() != sha:
        raise ValueError('Checksum mismatch in '+name)
def read(name):
    with open(name+'.csv') as stream:
        return list(csv.DictReader(stream))
def compare(row, key, value, tol=.001):
    if abs(float(row[key])-value)>tol:
        raise ValueError((row['group'],key,row[key],value))
for row in read('comparison'):
    g=row['group']
    def pick(name):
        return [s for s in read(name) if s['tag'].startswith(g)]
    for phase in ('fast','loaded','normal'):
        compare(row,phase,stats.mean(float(s['fps']) for s in pick('cadence') if s['phase']==phase))
    compare(row,'recovery',stats.mean(float(s['rate']) for s in pick('segments') if s['phase'] in ('return','resume1','resume2')))
    compare(row,'copy',96000/stats.median(float(s['ms']) for s in pick('batches') if s['kind']=='0' and s['rep']!='0'),.02)
    for phase in ('loaded','idle','cold'):
        times=sorted(float(s['key_ms']) for s in pick('inputs') if s['phase']==phase and s['key_ms'])
        compare(row,phase+'_p95',times[math.ceil(.95*len(times))-1])
print('PASS checksums, FPS, recovery, copy and input P95')
