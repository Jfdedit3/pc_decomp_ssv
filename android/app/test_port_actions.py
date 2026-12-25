from pathlib import Path
import subprocess,tempfile
root=Path(__file__).resolve().parents[2]
java=Path('C:/Portable/jdk-24.0.1/bin')
with tempfile.TemporaryDirectory(prefix='port-actions-') as temp:
 sources=[root/'android/app/src/org/splitsecond/port'/f'{name}.java' for name in ['SaveInstaller','QaParams']]+[root/'android/app/PortActionsCheck.java']
 subprocess.run([str(java/'javac.exe'),'-encoding','UTF-8','-d',temp,*map(str,sources)],check=True)
 subprocess.run([str(java/'java.exe'),'-cp',temp,'org.splitsecond.port.PortActionsCheck',temp],check=True)
