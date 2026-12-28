"""Exercise the shipped touch pulse state machine and its option table on the desktop JDK."""
from pathlib import Path
import json, os, subprocess, tempfile

root = Path(__file__).resolve().parents[2]
java = Path(os.environ.get('JAVA_HOME', 'C:/Portable/jdk-24.0.1'))/'bin'
sources = root/'android/app/src/org/splitsecond/port'
with tempfile.TemporaryDirectory() as output:
    subprocess.run([str(java/'javac.exe'), '-encoding', 'UTF-8', '-d', output,
        *[str(sources/name) for name in ('DriftTap.java','GasCruise.java','GameLanguage.java','PortText.java')],
        str(root/'android/app/DriftTapCheck.java')], check=True, timeout=60)
    subprocess.run([str(java/'java.exe'), '-cp', output, 'org.splitsecond.port.DriftTapCheck'], check=True, timeout=30)

options = {row['key']: row for row in json.loads((root/'android/port.json').read_text(encoding='utf-8'))['options']}
row = options['drift_tap']
assert row['default']=='1' and row['live'] and row['type']=='bool'
assert row['section']=='controls' and row['store']=='prefs:port:bool:driftTap'
languages = set(options['brake_help']['title'])
assert languages=={'en','ru','de','pl','fr','it','es'}
for field in ('title','short','hint'):
    assert set(row[field])==languages and all(row[field].values()), field
print('Drift on tap: live controls option, default on and all seven table languages passed')
