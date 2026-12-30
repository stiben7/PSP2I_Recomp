package com.psp2i.recomp;

import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.List;

/* javac -d OUT Json.java ReleaseNotes.java UpdateCheck.java UpdateCheckTest.java && java -cp OUT com.psp2i.recomp.UpdateCheckTest [releases.json] */
public final class UpdateCheckTest {
    static int n;
    static void eq(Object want, Object got, String what) {
        if (want == null ? got != null : !want.equals(got)) throw new AssertionError(what + ": want " + want + ", got " + got);
        n++;
    }
    static String rel(String tag, boolean draft, boolean pre, String asset, String url, String digest) {
        return "{\"tag_name\":\"" + tag + "\",\"draft\":" + draft + ",\"prerelease\":" + pre + ",\"body\":\"## New in\\n\\n* a\\n\\n## Credits\\n\\nb\",\"assets\":["
            + "{\"name\":\"" + asset + "\",\"size\":5,\"browser_download_url\":\"" + url + "\"" + (digest != null ? ",\"digest\":\"" + digest + "\"" : "") + "}]}";
    }
    static final String HEX = "sha256:" + new String(new char[64]).replace('\0', 'a'), DL = "https://github.com/stiben7/PSP2I_Recomp/releases/download/x/a.apk";
    static String ok(String tag, boolean pre) { return rel(tag, false, pre, "a.apk", DL, HEX); }
    static String newer(String now, boolean tests, String... r) {
        final StringBuilder b = new StringBuilder();
        for (UpdateCheck.Release x : UpdateCheck.newer(UpdateCheck.parse("[" + String.join(",", r) + "]"), now, tests)) b.append(x.name()).append(';');
        return b.toString();
    }
    static boolean bad(String json) { try { UpdateCheck.parse(json); return false; } catch (IllegalArgumentException e) { return true; } }

    public static void main(String[] a) throws Exception {
        eq("0.4", UpdateCheck.text("v0.4-android"), "tag"); eq("0.5 test 2", UpdateCheck.text("v0.5-test2-android"), "test tag"); eq("0.5.1", UpdateCheck.text("0.5.1"), "patch");
        eq(null, UpdateCheck.version("dev-testing"), "other tag"); eq(null, UpdateCheck.version("0.4-multiplayer-test"), "other version");
        eq("0.10;0.5;", newer("0.4", false, ok("v0.5-android", false), ok("v0.10-android", false), ok("v0.4-android", false), ok("v0.3-android", false)), "order");
        eq("", newer("0.5", false, ok("v0.5-android", false), ok("v0.5-test3-android", true)), "same version");
        eq("", newer("0.4", false, ok("v0.5-test1-android", true)), "tests hidden"); eq("0.5 test 1;", newer("0.4", true, ok("v0.5-test1-android", true)), "tests shown");
        eq("0.5;", newer("0.5-test9", false, ok("v0.5-android", false), ok("v0.5-test9-android", true)), "test to final");
        eq("", newer("0.4", false, ok("v0.5-android", true)), "pre-release without a test tag");
        eq("", newer("0.4", true, rel("v0.5-android", true, false, "a.apk", DL, HEX)), "draft");
        eq("", newer("0.4", true, rel("v0.5-android", false, false, "a.zip", DL, HEX)), "no apk");
        eq("", newer("0.4", true, rel("v0.5-android", false, false, "a.apk", DL, null)), "no digest"); eq("", newer("0.4", true, rel("v0.5-android", false, false, "a.apk", DL, "sha256:12")), "bad digest");
        for (String u : new String[] { "http://github.com/stiben7/PSP2I_Recomp/releases/download/x/a.apk", "https://github.com.evil.com/stiben7/PSP2I_Recomp/releases/download/x/a.apk",
                "https://github.com/other/PSP2I_Recomp/releases/download/x/a.apk", "https://a@github.com/stiben7/PSP2I_Recomp/releases/download/x/a.apk",
                "https://github.com/stiben7/PSP2I_Recomp/releases/download/../../../../other/r/a.apk" })
            eq("", newer("0.4", true, rel("v0.5-android", false, false, "a.apk", u, HEX)), u);
        eq(true, bad("{\"message\":\"rate limit\"}"), "error answer"); eq(true, bad("<html>"), "html"); eq(true, bad(""), "empty"); eq("", newer("0.4", true), "no releases");
        eq("• a", ReleaseNotes.plain(UpdateCheck.changes("intro\n\n## Install\n\nx\n\n## New in 0.4\n\n* a\n\n## Credits\n\nb")), "changes only");
        eq("just text", ReleaseNotes.plain(UpdateCheck.changes("just text")), "plain notes");
        if (a.length > 0) {
            final List<UpdateCheck.Release> l = UpdateCheck.parse(new String(Files.readAllBytes(Paths.get(a[0])), "UTF-8"));
            for (UpdateCheck.Release r : l) System.out.println(r.name() + " " + UpdateCheck.mb(r.size) + " " + r.sha256 + " test=" + r.test);
            for (UpdateCheck.Release r : UpdateCheck.newer(l, "0.3", false)) System.out.println("== from 0.3: " + r.name() + "\n" + ReleaseNotes.plain(UpdateCheck.changes(r.notes)));
        }
        System.out.println("ok " + n);
    }
}
