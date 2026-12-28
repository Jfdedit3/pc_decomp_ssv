"""Run the Android-independent gas latch tests with the project's desktop JDK."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
java = Path('C:/Portable/jdk-24.0.1/bin')
with tempfile.TemporaryDirectory() as temp:
    subprocess.run([str(java/'javac.exe'), '-Xlint:all', '-encoding', 'UTF-8', '-d', temp,
                    str(root/'android/app/src/org/splitsecond/port/GasCruise.java'),
                    str(root/'android/app/GasCruiseCheck.java')], check=True)
    subprocess.run([str(java/'java.exe'), '-cp', temp, 'org.splitsecond.port.GasCruiseCheck'], check=True)
