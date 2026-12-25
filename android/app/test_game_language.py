from pathlib import Path
import subprocess,tempfile
root=Path(__file__).resolve().parents[2]
java=Path('C:/Portable/jdk-24.0.1/bin')
with tempfile.TemporaryDirectory(prefix='game-language-') as temp:
 subprocess.run([str(java/'javac.exe'),'-encoding','UTF-8','-d',temp,str(root/'android/app/src/org/splitsecond/port/GameLanguage.java'),str(root/'android/app/LanguageCheck.java')],check=True)
 subprocess.run([str(java/'java.exe'),'-cp',temp,'org.splitsecond.port.LanguageCheck',temp],check=True)
