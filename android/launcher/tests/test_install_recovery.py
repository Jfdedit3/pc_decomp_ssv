"""Crash boundaries, archive warning and artifact cleanup using production methods."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import re
from test_shared_folders import method


def check(root, folder, mode="all"):
    source = (root / "android/src/port/launcher/Install.java").read_text(encoding="utf-8")
    activity = (root / "android/src/port/launcher/LauncherActivity.java").read_text(encoding="utf-8")
    ask = method(activity, "private void askImport(")
    warning_end = ask.index("            if (part.compressed") if "            if (part.compressed" in ask else ask.index("\n        }\n        File first")
    warning = ask[ask.index("            if (!part.part.optional)"):warning_end]
    # Execute the actual unpack publication tail; substitute only the crash checkpoint.
    unpack = method(source, "private void unpack(")
    tail = unpack[unpack.rindex("                check();") + len("                check();"):unpack.index("            } catch")]
    tail = tail.replace("staged.renameTo(durable)", "rename(staged, durable)")
    declarations = ["static void add(", "static boolean recover(", "static void commit(",
                    "static void delete(", "static boolean isLink(", "static String key(",
                    "static String mount(", "static File sidecar(", "static File archiveIndex(",
                    "static Spec.Part coupledBase(", "static void record(", "static void choose("]
    methods = "\n".join(method(source, d) for d in declarations)
    methods = methods.replace("source.renameTo(dest)", "rename(source, dest)")
    with tempfile.TemporaryDirectory(prefix="install-recovery-", dir=folder) as temp:
        work = Path(temp)
        files = {
            "android/content/Context.java": "package android.content;import java.io.File;public class Context {File f;public Context(File f){this.f=f;}public File getFilesDir(){return f;}}",
            "port/launcher/State.java": (root / "android/src/port/launcher/State.java").read_text(encoding="utf-8"),
            "port/launcher/RecoveryCheck.java": '''package port.launcher;
import java.io.*;import java.nio.file.*;import java.util.*;import android.content.Context;
class Work {static void warn(String s,Throwable t){}}
class Failure extends IOException {static final int READ_ONLY=1,IO=2;Failure(int c,String s){super(s);}}
class Spec {static class Part {String id="base",folder="game",folderGroup="";Object title="Quarry",firstArchiveOffer;boolean optional,fixed;}
static class Distribution {String id="racer";List<Part> parts=new ArrayList<>();}}
class Install {
static final String PART=".part",OLD=".old",MOVE=".move",MOVEADD=".moveadd";
static boolean present(Spec.Part p,File f){return new File(f,p.id+".dat").isFile();}
static File waiting;
static File folder(Context c,Spec s,Spec.Distribution d,Spec.Part p){return waiting;}
static class ArchivePart {Spec.Part part;Spec.Distribution distribution;ArchivePart(Spec.Distribution d,Spec.Part p){distribution=d;part=p;}}
static int step,stop;
static class Crash extends Error {}
static boolean rename(File a,File b){boolean ok=a.renameTo(b);if(ok&&++step==stop)throw new Crash();return ok;}
static void finish(File staged,File target,boolean add)throws IOException {
''' + tail + "\n}\n" + methods + '''
}
class Texts {static final int ADDON_SEPARATE=269,ADDON_ARCHIVE=270;
static String of(Context c,Object t){return t.toString();}
static String fmt(Context c,int id,Object... a){return id+":"+a[0]+":"+a[1];}}
public class RecoveryCheck extends Context {
Spec spec=new Spec();RecoveryCheck(File f){super(f);}
String warning(Install.ArchivePart part,File target,boolean mountable){StringBuilder body=new StringBuilder();
''' + warning + '''
return body.toString();}
static void put(File f)throws Exception{f.getParentFile().mkdirs();Files.write(f.toPath(),new byte[]{7});}
static void check(boolean b,String s){if(!b)throw new AssertionError(s);}
static void firstArchive(File root,boolean mountedBase)throws Exception{
    Context c=new Context(root);
    Spec.Distribution d=new Spec.Distribution();
    Spec.Part base=new Spec.Part(),modes=new Spec.Part(),quarry=new Spec.Part();
    modes.id="modes";modes.optional=true;modes.firstArchiveOffer="Extra modes";
    quarry.id="quarry";quarry.optional=true;
    d.parts.add(base);d.parts.add(modes);d.parts.add(quarry);
    String key=Install.key(d,modes),source="content://downloads/modes.zip";
    File side=Install.sidecar(c,d,modes),index=Install.archiveIndex(c,d,modes),cached=new File(side,"keep.dat");
    put(index);put(cached);
    Install.record(c,d,modes,side,source);
    Install.record(c,d,quarry,Install.sidecar(c,d,quarry),"quarry.zip");
    File game=mountedBase?Install.sidecar(c,d,base):new File(root,"game");
    if(mountedBase)Install.record(c,d,base,game,"game.zip");else Install.choose(c,d,base,game);
    Context reopened=new Context(root);
    check(Install.mount(reopened,d,modes).equals(source),"the first game choice dropped the offered ZIP");
    check(State.get(reopened,State.CHOICES,key,"").equals(side.getAbsolutePath()),"the ZIP lost its sidecar path");
    check(Install.mount(reopened,d,quarry).isEmpty(),"an add-on without an offer followed the first game choice");
    if(mountedBase)Install.record(c,d,base,game,"other.zip");else Install.choose(c,d,base,new File(root,"other"));
    check(Install.mount(c,d,modes).isEmpty(),"a replacement game kept the previous ZIP");
    check(index.isFile()&&cached.isFile(),"updating choices removed the add-on files");
    if(mountedBase){
        // A saved base archive still counts as a prior selection if its folder key is missing.
        State.put(c,State.CHOICES,Install.key(d,base),null);
        Install.record(c,d,modes,side,source);
        Install.record(c,d,base,game,"replacement.zip");
        check(Install.mount(c,d,modes).isEmpty(),"a previous base archive was mistaken for a first choice");
    }
}
public static void main(String[] args)throws Exception {
File root=new File(args[0]);String mode=args[1];
if(mode.equals("cleanup")||mode.equals("all")){
firstArchive(new File(root,"folder-first"),false);
firstArchive(new File(root,"archive-first"),true);
}
if(mode.equals("crash")||mode.equals("all"))for(int stop=0;stop<=6;stop++){
File target=new File(root,"crash-"+stop),staged=new File(target+".part");
put(new File(target,"quarry.dat"));
String[] paths={"ssversion.ini","data/resident.ark","data/extra.ark","movies/intro.bik",".nomedia"};
for(String p:paths)put(new File(staged,p));
Install.step=0;Install.stop=stop;
try{if(stop!=0)Install.finish(staged,target,true);}catch(Install.Crash expected){}
Install.stop=0;Install.recover(target);Install.recover(target);
boolean present=new File(target,"ssversion.ini").isFile()&&new File(target,"data/resident.ark").isFile();
boolean complete=true;for(String p:paths)complete&=new File(target,p).isFile();
check(!present||complete,"partial game reported installed after rename "+stop);
check(stop==0?!present:complete,"durable merge lost files after rename "+stop);
check(new File(target,"quarry.dat").isFile(),"Quarry lost");
}
if(mode.equals("cleanup")||mode.equals("all")){
Context c=new Context(root);Spec.Distribution d=new Spec.Distribution();Spec.Part p=new Spec.Part();d.parts.add(p);
File side=Install.sidecar(c,d,p),index=Install.archiveIndex(c,d,p);
File save=new File(root,"userdata/Documents/profile.sav"),user=new File(root,"userdata/options"),overlay=new File(root,"userdata/overlay/written.dat");
put(save);put(user);put(overlay);put(new File(side,"cache.dat"));put(index);
Install.record(c,d,p,side,"game.zip");Install.choose(c,d,p,new File(root,"normal"));
check(!side.exists()&&!index.exists(),"unused sidecar/index retained");
check(save.isFile()&&user.isFile()&&overlay.isFile(),"player files deleted");
put(new File(side,"shared.dat"));put(index);Install.record(c,d,p,side,"game.zip");
State.put(c,State.CHOICES,"part.other.quarry",side.getAbsolutePath());
Install.choose(c,d,p,new File(root,"normal"));check(side.isDirectory()&&index.isFile(),"shared artifacts deleted");
State.put(c,State.CHOICES,"part.other.quarry",null);
Install.choose(c,d,p,new File(root,"normal"));check(side.isDirectory()&&index.isFile(),"folder choice deleted artifacts without old mount");
Install.record(c,d,p,side,"game.zip");Install.choose(c,d,p,side);
check(side.isDirectory()&&index.isFile(),"chosen sidecar deleted");
}
if(mode.equals("warning")||mode.equals("all")){
RecoveryCheck ui=new RecoveryCheck(root);Spec.Distribution d=new Spec.Distribution();Spec.Part base=new Spec.Part(),addon=new Spec.Part();
addon.id="quarry";addon.optional=true;d.parts.add(base);d.parts.add(addon);
File waiting=new File(root,"waiting");put(new File(waiting,"quarry.dat"));Install.waiting=waiting;
Install.ArchivePart plan=new Install.ArchivePart(d,base);
check(ui.warning(plan,waiting,true).startsWith("270:"),"archive choice silently drops waiting Quarry at default target");
check(ui.warning(plan,waiting,false).isEmpty(),"unpacking into waiting folder must not warn");
check(ui.warning(plan,new File(root,"other"),false).startsWith("269:"),"separate folder warning lost");
State.put(ui,State.CHOICES,Install.key(d,addon)+".mount","quarry.zip");
check(ui.warning(plan,waiting,true).isEmpty(),"mounted addition described as unpacked");
State.put(ui,State.CHOICES,Install.key(d,addon)+".mount",null);
new File(waiting,"quarry.dat").delete();check(ui.warning(plan,waiting,true).isEmpty(),"missing addition warning");
}
System.out.println("PASS "+mode);
}}
''',
        }
        for name, data in files.items():
            path = work / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(data, encoding="utf-8")
        java = Path(os.environ["JAVA_HOME"]) / "bin"
        subprocess.run([str(java / "javac.exe"), "--release", "8", "-Xlint:-options", "-d", str(work), *[str(work / p) for p in files]], check=True)
        if mode in ("warning", "all"):
            texts = (root / "android/src/port/launcher/Texts.java").read_text(encoding="utf-8")
            if "ADDON_ARCHIVE" in texts:
                row = texts[texts.index('{"%1$s is unpacked'):]
                row = row[:row.index("},")]
                translations = re.findall(r'"([^"\n]+)"', row)
                assert len(translations) == 8 and all("%1$s" in t and "%2$s" in t for t in translations)
        subprocess.run([str(java / "java.exe"), "-ea", "-cp", str(work), "port.launcher.RecoveryCheck", str(work / "state"), mode], check=True)
    return True


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="launcher-recovery-") as temp:
        check(Path(__file__).resolve().parents[1], Path(temp), sys.argv[1] if len(sys.argv) > 1 else "all")
