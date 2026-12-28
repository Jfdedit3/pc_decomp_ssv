"""Saved option ordering, legacy activity callback and installation offer lifetime."""
from pathlib import Path
import json, subprocess, tempfile
root = Path(__file__).resolve().parents[2]
java = Path('C:/Portable/jdk-24.0.1/bin')
with tempfile.TemporaryDirectory() as out:
    source = root/'android/app/src/org/splitsecond/port'
    subprocess.run([str(java/'javac.exe'), '-encoding', 'UTF-8', '-d', out, *[str(source/(name+'.java')) for name in ('CornerHelp','RaceHints','PortText','GameLanguage')], str(root/'android/app/CornerHelpCheck.java')], check=True)
    subprocess.run([str(java/'java.exe'), '-cp', out, 'org.splitsecond.port.CornerHelpCheck'], check=True)
spec = json.loads((root/'android/port.json').read_text(encoding='utf-8'))
option = next(o for o in spec['options'] if o['key'] == 'brake_help')
assert option['default'] == '4'
assert [c['value'] for c in option['choices']] == ['0','4','1','2','3']
assert set(option['choices'][1]['title']) == {'en','ru','de','pl','fr','it','es'}
print('corner help: shipped option default, choice order and seven translations passed')
