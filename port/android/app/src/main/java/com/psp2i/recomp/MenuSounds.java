package com.psp2i.recomp;

import android.content.Context;
import android.media.AudioAttributes;
import android.media.SoundPool;

import java.io.File;

/* The launcher's sounds: the game's own cursor, confirm and back, which the running game saves in the app's private folder
   (port/host/menu_sounds.c). Until the game has run once there are none and the launcher is silent. */
final class MenuSounds {
    private static final String[] FILES = { "move.wav", "confirm.wav", "back.wav" };
    static final int MOVE = 0, CONFIRM = 1, BACK = 2;
    private final int[] id = new int[FILES.length];
    private final SoundPool pool = new SoundPool.Builder().setMaxStreams(4).setAudioAttributes(new AudioAttributes.Builder()
        .setUsage(AudioAttributes.USAGE_GAME).setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build()).build();
    boolean on;

    MenuSounds(Context c, boolean on) {
        this.on = on;
        for (int i = 0; i < FILES.length; i++) {
            File f = new File(c.getFilesDir(), "menu_sounds/" + FILES[i]);
            if (!f.isFile() && c.getPackageName().endsWith(".setupcopy")) f = new File(c.getExternalFilesDir(null), "menu_sounds/" + FILES[i]);   // the test copy never ran the game
            if (f.isFile()) id[i] = pool.load(f.getPath(), 1);
        }
    }

    void play(int which) { if (on && id[which] != 0) pool.play(id[which], 0.6f, 0.6f, 1, 0, 1f); }
    void close() { pool.release(); }
}
