package org.splitsecond.port;
import java.nio.file.*;
import java.nio.charset.StandardCharsets;
import java.util.*;
public final class PortActionsCheck {
    static void check(boolean value) { if (!value) throw new AssertionError(); }
    public static void main(String[] args) throws Exception {
        Path root=Paths.get(args[0]), source=root.resolve("_save.sav"), dir=root.resolve("profiles");
        byte[] save=new byte[57484]; Arrays.fill(save,(byte)42); Files.write(source,save);
        SaveInstaller.install(source.toFile(),dir.toFile());
        check(Arrays.equals(save,Files.readAllBytes(dir.resolve("_534446534446.sav"))));
        check(!Files.exists(dir.resolve("config_ss.cfg")));
        Files.write(dir.resolve("_534446534446.sav"),new byte[]{1,2}); Files.write(dir.resolve("_aabb.sav"),new byte[]{3});
        Files.write(dir.resolve("config_ss.cfg"),new byte[]{4});
        SaveInstaller.install(source.toFile(),dir.toFile());
        check(Arrays.equals(save,Files.readAllBytes(dir.resolve("_aabb.sav"))));
        try(java.util.stream.Stream<Path> files=Files.list(dir)) { check(files.filter(p->p.toString().contains(".bak-")).count()==2); }
        try(java.util.stream.Stream<Path> files=Files.list(dir)) { for(Path p:(Iterable<Path>)files.filter(p->p.toString().contains(".bak-"))::iterator) check(Files.size(p)==(p.getFileName().toString().startsWith("_aabb")?1:2)); }
        check(Files.readAllBytes(dir.resolve("config_ss.cfg"))[0]==4);
        Files.write(source,new byte[]{9});
        try { SaveInstaller.install(source.toFile(),dir.toFile()); throw new AssertionError(); } catch(java.io.IOException expected) { }
        check(Arrays.equals(save,Files.readAllBytes(dir.resolve("_aabb.sav"))));
        String baseline="UI/:\r\n\t'All GameModes Unlocked' = true;\r\nPCcheat/:\r\n\t'Game Branded Car' = true;\r\nSSAI/Debug Cheats/:\r\n\t'AI Full Power Bar' = false; # retained\r\n";
        Map<String,String> all=new HashMap<>();
        all.put("ai_full_power_bar","true");
        all.put("slow_motion","0.25");all.put("fast_motion","1.6");
        String merged=QaParams.merge(baseline,all);
        check(merged.contains("'AI Full Power Bar' = true; # retained"));check(merged.contains("'Slow Motion cheat speed' = 0.25;"));check(merged.contains("'Fast Motion cheat speed' = 1.6;"));
        check(merged.contains("'Game Branded Car' = true;"));check(merged.equals(QaParams.merge(merged,all)));
        check(QaParams.merge(baseline,Collections.emptyMap()).equals(baseline));
        Path params=root.resolve("SplitSecond.params");Files.write(params,baseline.getBytes(StandardCharsets.ISO_8859_1));
        QaParams.write(params.toFile(),all); QaParams.write(params.toFile(),Collections.emptyMap());
        check(Arrays.equals(Files.readAllBytes(params),baseline.getBytes(StandardCharsets.ISO_8859_1)));
        check(Arrays.equals(Files.readAllBytes(Paths.get(params+".orig")),Files.readAllBytes(params)));
        System.out.println("PASS: save create/backup/replace/config/size, QA baseline round-trip/idempotence/speeds");
    }
}
