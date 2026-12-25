"""Zones, tilt steering and hint counter of the immersive layout (ImmersiveCheck.java), on the PC."""
from pathlib import Path
import subprocess, tempfile
root = Path(__file__).resolve().parents[2]
java = Path('C:/Portable/jdk-24.0.1/bin')
with tempfile.TemporaryDirectory() as temp:
    sources = [root/'android/app/src/org/splitsecond/port'/f'{name}.java' for name in ('ImmersiveTouch', 'TiltSteering', 'RaceHints')]
    subprocess.run([str(java/'javac.exe'), '-Xlint:all', '-encoding', 'UTF-8', '-d', temp, *map(str, sources), str(root/'android/app/ImmersiveCheck.java')], check=True)
    subprocess.run([str(java/'java.exe'), '-cp', temp, 'org.splitsecond.port.ImmersiveCheck'], check=True)
