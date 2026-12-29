"""Exercise the launcher's one-time ZIP offer and archive-plan checks on the JVM."""
from pathlib import Path
import re
import subprocess
import tempfile
from test_group_ui import method


def check(root, folder):
    from run_tests import java_tool
    src = root / "android/src/port/launcher"
    activity = (src / "LauncherActivity.java").read_text(encoding="utf-8")
    methods = "\n".join(method(activity, signature) for signature in (
        "private static final class FileStatus", "private List<String> missing(",
        "private static Spec.Part offeredPart(", "private boolean firstArchiveOffer(",
        "private static boolean matchesOffer("))
    for name in ("playReady", "ready", "idle"):
        methods += "\n" + re.search(r"    private boolean " + name + r"\([^\n]+", activity).group()
    start = activity.index('if (state != null ? state.getBoolean("firstArchivePending")')
    end = "firstArchive = offeredPart(selected);"
    offer_init = activity[start:activity.index(end, start) + len(end)]
    archive = method((src / "Install.java").read_text(encoding="utf-8"), "static final class ArchivePart")
    program = r'''
import java.io.File;
import java.util.*;
class Spec {
    static class Part {
        String id, title, firstArchiveOffer, enabledOption;
        Map<String,Long> sizes=new HashMap<>();
        Part(String id){this.id=title=id;}
    }
    static class Distribution {String id="game"; List<Part> parts=new ArrayList<>();}
    static class Option {String title="Xbox";}
    Option option(String key){return new Option();}
}
class Zip {static class Entry {long size; Entry(long size){this.size=size;}}}
class Install {
    /* ARCHIVE */
}
class State {
    static final String CHOICES="choices";
    static Properties saved=new Properties();
    static String get(Object c,String file,String key,String fallback){return saved.getProperty(key,fallback);}
    static boolean put(Object c,String file,String key,String value){saved.setProperty(key,value);return true;}
}
class Launch {
    static boolean partEnabled(OfferCheck c,Spec.Part p){return c.enabled;}
    static boolean present(OfferCheck c,Spec.Distribution d){return c.present;}
    static boolean running(OfferCheck c,Spec.Distribution d){return c.running;}
}
class Work {
    static boolean blocked, working;
    static boolean blocksPlay(){return blocked;}
    static boolean busy(){return working;}
}
class Storage {static boolean allFiles(OfferCheck c){return c.access;}}
class Pickers {static final int ZIP=1;}
class Texts {
    static final int GAME_FILES=1,E_SAVE_OPTION=2,CHOOSE_ZIP=3,NOT_NOW=4;
    static int t(Object c,int id){return id;}
    static String of(Object c,String text){return text;}
}
class OfferCheck {
    /* PRODUCTION */
    final Spec spec=new Spec();
    final Spec.Distribution selected=new Spec.Distribution();
    final Spec.Part game=new Spec.Part("base"), modes=new Spec.Part("modes");
    final FileStatus installed=new FileStatus();
    final int ASK_OFFER_ZIP=22;
    Spec.Part firstArchive;
    boolean visible=true, focus=true, access=true, enabled=true, autoLaunchPending=true;
    boolean finishAfterLaunch, initializing, scanningFiles, playRequestedPending, running, present=true;
    String busy;
    static final String EXTRA_SHOW="show";
    OfferCheck getIntent(){return this;}
    boolean getBooleanExtra(String key,boolean fallback){return fallback;}
    boolean getBoolean(String key){return firstArchive!=null;}
    int shown,picked;
    boolean hasWindowFocus(){return focus;}
    boolean needsAllFiles(){return true;}
    void note(int section,int message,boolean error){throw new AssertionError();}
    File downloadsFolder(){return new File("Downloads");}
    void pick(int kind,int request,File dir){
        assert kind==Pickers.ZIP && request==ASK_OFFER_ZIP && dir.equals(downloadsFolder());
        picked++;
    }
    interface Click {void click(Object dialog,int which);}
    class Ui {
        Click accept,skip;
        Ui dialog(){return this;}
        Ui setTitle(String text){return this;}
        Ui setMessage(String text){assert text.equals(modes.firstArchiveOffer);return this;}
        Ui setPositiveButton(int text,Click c){assert text==Texts.CHOOSE_ZIP;accept=c;return this;}
        Ui setNegativeButton(int text,Click c){assert text==Texts.NOT_NOW;skip=c;return this;}
        void show(Ui dialog){shown++;}
    }
    Ui ui=new Ui();
    OfferCheck(){
        selected.parts.add(game);
        assert offeredPart(selected)==null;
        modes.firstArchiveOffer="Choose modes ZIP";
        modes.enabledOption="xbox_modes_enabled";
        modes.sizes.put("modes/deadline.bin",100L);
        modes.sizes.put("data/audio.wav",200L);
        selected.parts.add(modes);
        OfferCheck state=null;
        String last=selected.id; // An existing installation can still be eligible.
        /* OFFER_INIT */
        assert firstArchive==modes;
        installed.missing.put(game,Collections.singletonList("resident.ark"));
        installed.missing.put(modes,Collections.singletonList("modes/deadline.bin"));
    }
    void baseReady(boolean unpacked){
        installed.ready.add(selected);
        installed.missing.put(game,Collections.emptyList());
        if(unpacked)installed.unpacked.add(new File("game"));
    }
    void deferred(boolean waitingForWindow){
        assert firstArchiveOffer()==waitingForWindow;
        assert shown==0 && picked==0 && firstArchive==modes && State.saved.isEmpty();
    }
    static void entry(Install.ArchivePart a,String path,long size){a.paths.add(path);a.entries.add(new Zip.Entry(size));}
    public static void main(String[] args){
        OfferCheck c=new OfferCheck();
        c.deferred(false); // No base files. The offer must not block their picker.
        c.baseReady(false);
        c.present=false;c.deferred(false);c.present=true;
        c.running=true;c.deferred(false);c.running=false;
        c.access=false;c.deferred(false);c.access=true;
        c.scanningFiles=true;c.deferred(false);c.scanningFiles=false;
        Work.blocked=true;c.deferred(false);Work.blocked=false;
        c.visible=false;c.deferred(true);c.visible=true;
        c.focus=false;c.deferred(true);c.focus=true;
        Work.working=true;c.deferred(true);Work.working=false;
        assert c.firstArchiveOffer() && c.shown==1 && !c.autoLaunchPending;
        assert !c.firstArchiveOffer() && c.shown==1;
        if(c.ui.skip!=null)c.ui.skip.click(null,Texts.NOT_NOW);
        assert c.picked==0;
        c=new OfferCheck();c.baseReady(false);
        assert !c.firstArchiveOffer() && c.shown==0 : "skip survives recreation";
        State.saved.clear();c=new OfferCheck();c.baseReady(false);
        c.installed.missing.put(c.modes,Collections.emptyList());
        assert !c.firstArchiveOffer() && c.shown==0 : "already mounted";
        State.saved.clear();c=new OfferCheck();c.baseReady(true);c.enabled=false;
        assert !c.firstArchiveOffer() && c.shown==0;
        State.saved.clear();c=new OfferCheck();
        c.deferred(false);c.autoLaunchPending=false;c.baseReady(true);
        assert c.firstArchiveOffer() && c.shown==1 && c.picked==0 : "base folder now ready";
        c.ui.accept.click(null,Texts.CHOOSE_ZIP);assert c.picked==1;

        Install.ArchivePart base=new Install.ArchivePart(c.selected,c.game,"");
        Install.ArchivePart zip=new Install.ArchivePart(c.selected,c.modes,"");
        List<Install.ArchivePart> plan=Collections.singletonList(zip);
        assert !matchesOffer(Collections.emptyList(),c.modes);
        entry(zip,"Modes/Deadline.bin",100);
        assert !matchesOffer(plan,c.modes) : "missing audio";
        entry(zip,"data/audio.wav",201);
        assert !matchesOffer(plan,c.modes) : "wrong size";
        zip.entries.get(1).size=200;
        assert matchesOffer(plan,c.modes) : "complete, case insensitive";
        base.paths.addAll(zip.paths);base.entries.addAll(zip.entries);
        assert !matchesOffer(Collections.singletonList(base),c.modes) : "right sizes, wrong part";
        assert !matchesOffer(Arrays.asList(zip,base),c.modes);
        zip.also.add(base);assert !matchesOffer(plan,c.modes);zip.also.clear();
        entry(zip,"modes/deadline.bin",100);
        assert !matchesOffer(plan,c.modes) : "duplicate ignoring case";
        System.out.println("first archive: Play readiness, focus, access, running game, skip, recreation, installed, disabled and ZIP plans passed");
    }
}
'''.replace("/* PRODUCTION */", methods).replace("/* ARCHIVE */", archive).replace("/* OFFER_INIT */", offer_init)
    path = folder / "OfferCheck.java"
    path.write_text(program, encoding="utf-8")
    subprocess.run([java_tool("javac"), "--release", "8", "-Xlint:-options", "-encoding", "UTF-8", "-d", str(folder), str(path)], check=True)
    subprocess.run([java_tool("java"), "-ea", "-cp", str(folder), "OfferCheck"], check=True)
    return True


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        check(Path(__file__).resolve().parents[1], Path(folder))
