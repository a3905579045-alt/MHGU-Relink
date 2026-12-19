package com.mhgu.relink;

import android.Manifest;
import android.app.Dialog;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.Process;
import android.util.Log;
import android.util.TypedValue;
import android.view.Display;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.libsdl.app.SDLActivity;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Arrays;

/**
 * MHGU: la actividad de SDL que arranca el runtime (libmain.so, SDL_main en runtime/main.c).
 *
 * Los archivos del jugador van en la carpeta externa de la app (Android/data/com.mhgu.relink/files), o en la que el
 * jugador elija en Opciones del menú (FilesFolderActivity: ajustes, partida, mods, trucos, capturas y log.txt):
 *   data/exefs, data/romfs  la copia propia del juego, si no se eligió otra carpeta (GameFolderActivity); no se mueve
 *   mods/, cheats/          como en PC
 *   mhgurecomp.ini, log.txt, cache/, Saves/
 */
public class GameActivity extends SDLActivity {
    private static final String TAG = "MHGU";
    public static final String EXTRA_LANGUAGE = "com.mhgu.relink.LANGUAGE";

    @Override
    protected String[] getLibraries() {
        return new String[] { "c++_shared", "SDL3", "mhguffmpeg", "main" };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        prepareFiles();
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        hideFromAccessibility(getWindow());
        unbufferedSticks();
        pickRefreshRate();
        DualScreen.init(this);
    }

    @Override
    protected void onResume() {
        super.onResume();
        stopService(new Intent(this, OnlineSessionService.class));
        pickRefreshRate();
        unbufferedSticks();
        DualScreen.resumed(true);
    }

    @Override
    protected void onPause() {
        DualScreen.resumed(false);
        if (isMultiplayerActive()) {
            Intent service = new Intent(this, OnlineSessionService.class);
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) startForegroundService(service);
            else startService(service);
        }
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        DualScreen.destroy();
        super.onDestroy();
    }

    static View sdlView() { return mSurface; }

    // An accessibility service (a button remapper, an autoclicker, Select to Speak, TalkBack...) could put its focus on
    // the game's full-screen view, and Android then drew its green focus box around the whole screen until the game was
    // restarted. A screen reader has nothing to read in the game, so its views aren't offered to those services at all.
    // (Services that watch keys or the foreground app still work: they don't need the views. Dialogs are their own
    // windows and stay readable.) DualScreen does the same for the bottom screen.
    static void hideFromAccessibility(Window w) {
        if (w != null) w.getDecorView().setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS);
    }

    // Android holds a controller's stick, trigger and (on many pads) d-pad movement back until the screen's next frame
    // and hands it over then, batched: up to a refresh (16.7 ms at 60 Hz) of input lag that a PC doesn't have. Buttons
    // aren't held. Asked on the window's root view, which the window reads it from (0 first: asking for the same
    // source again isn't passed on, and the window may not have been there to hear the first time).
    private void unbufferedSticks() {
        if (Build.VERSION.SDK_INT < 30 || getWindow() == null) return;
        View v = getWindow().getDecorView();
        v.requestUnbufferedDispatch(InputDevice.SOURCE_CLASS_NONE);
        v.requestUnbufferedDispatch(InputDevice.SOURCE_CLASS_JOYSTICK);
    }

    static boolean isMultiplayerActive() {
        try {
            return nativeIsMultiplayerActive();
        } catch (UnsatisfiedLinkError e) {
            return false;
        }
    }

    private static native boolean nativeIsMultiplayerActive();

    /**
     * [Voice] el chat de voz (runtime/voice.c, por JNI desde el hilo de SDL): pide el micrófono si todavía no está
     * concedido. La petición se hace en el hilo de la interfaz; el chat consulta hasMicrophonePermission() antes de
     * abrir la captura, también tras la respuesta.
     */
    public static void requestMicrophone() {
        SDLActivity activity = mSingleton;
        if (!(activity instanceof GameActivity)) return;
        GameActivity game = (GameActivity) activity;
        game.runOnUiThread(() -> {
            if (hasMicrophonePermission()) return;
            game.requestPermissions(new String[] {Manifest.permission.RECORD_AUDIO}, MICROPHONE_REQUEST);
        });
    }

    /** El micrófono está concedido ahora (no lo pide): lo consulta el chat de voz al empezar a hablar. */
    public static boolean hasMicrophonePermission() {
        SDLActivity activity = mSingleton;
        return activity != null
                && activity.checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED;
    }

    private static final int MICROPHONE_REQUEST = 0x4d43;  // (el requestCode de requestPermissions: "MC")

    private static final int TOUCH_ICON_REQUEST = 0x5449;
    private boolean touchIconPending;
    private static native void nativeTouchIconResult(int status, String hash);

    public static void chooseTouchIcon(int language) {
        SDLActivity activity = mSingleton;
        if (!(activity instanceof GameActivity)) {
            nativeTouchIconResult(-2, null);
            return;
        }
        GameActivity game = (GameActivity) activity;
        game.runOnUiThread(() -> {
            if (game.touchIconPending) return;
            Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            pick.addCategory(Intent.CATEGORY_OPENABLE);
            pick.setType("image/*");
            pick.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            game.touchIconPending = true;
            try {
                game.startActivityForResult(pick, TOUCH_ICON_REQUEST);
            } catch (RuntimeException e) {
                game.touchIconPending = false;
                Log.w(TAG, "touch icon picker unavailable", e);
                nativeTouchIconResult(-2, null);
            }
        });
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode != TOUCH_ICON_REQUEST) {
            super.onActivityResult(requestCode, resultCode, data);
            return;
        }
        if (!touchIconPending) return;
        if (resultCode != RESULT_OK || data == null || data.getData() == null) {
            touchIconPending = false;
            nativeTouchIconResult(-1, null);
            return;
        }
        android.net.Uri image = data.getData();
        File root = FilesFolder.get(this);
        new Thread(() -> {
            String hash = null;
            try {
                hash = TouchIconImport.importImage(getContentResolver(), image, root);
            } catch (Exception | OutOfMemoryError e) {
                Log.w(TAG, "touch icon import failed", e);
            }
            final String imported = hash;
            runOnUiThread(() -> {
                touchIconPending = false;
                nativeTouchIconResult(imported == null ? -2 : 1, imported);
            });
        }, "touch-icon-import").start();
    }

    /**
     * "Guardar y reiniciar" del menú de opciones (runtime/ui.c restart_application, por JNI desde el hilo de SDL):
     * PhoenixActivity, en su propio proceso, espera a que este termine (el código nativo hace exit(0) al volver de acá,
     * y su atexit guarda la caché de pipelines) y lanza la app de nuevo. Si no se puede, una excepción: el menú dice
     * entonces que el reinicio falló y el juego sigue.
     */
    public static void restartApp() {
        SDLActivity activity = mSingleton;
        if (activity == null) throw new IllegalStateException("restartApp: no activity");
        Intent intent = new Intent(activity, PhoenixActivity.class);
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        intent.putExtra(PhoenixActivity.EXTRA_PID, Process.myPid());
        activity.startActivity(intent);
        Log.i(TAG, "restart: PhoenixActivity, pid " + Process.myPid());
    }

    /** Los carteles del programa (SDL_ShowMessageBox) con los colores de las ventanas del juego. */
    @Override
    protected void messageboxCreateAndShow(Bundle args) {
        final int wine = Color.rgb(38, 18, 14), cream = Color.rgb(240, 228, 200), gold = Color.rgb(226, 182, 92);
        final int bronze = Color.rgb(62, 38, 22), edge = Color.rgb(196, 150, 70);
        final Dialog dialog = new Dialog(this);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        dialog.setCancelable(false);
        dialog.setOnDismissListener(d -> {
            synchronized (messageboxSelection) {
                messageboxSelection.notify();
            }
        });

        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(24), dp(16), dp(24), dp(18));
        GradientDrawable plate = new GradientDrawable();
        plate.setColor(wine);
        plate.setStroke(dp(2), edge);
        plate.setCornerRadius(dp(6));
        box.setBackground(plate);

        TextView title = new TextView(this);
        title.setText(args.getString("title"));
        title.setTextColor(gold);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 19);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setGravity(Gravity.CENTER);
        box.addView(title);
        View rule = new View(this);
        rule.setBackgroundColor(edge);
        LinearLayout.LayoutParams ruleSize = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(1));
        ruleSize.setMargins(0, dp(10), 0, dp(14));
        box.addView(rule, ruleSize);
        TextView message = new TextView(this);
        message.setText(args.getString("message"));
        message.setTextColor(cream);
        message.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        message.setGravity(Gravity.CENTER);
        box.addView(message);

        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER);
        row.setPadding(0, dp(16), 0, 0);
        int[] ids = args.getIntArray("buttonIds");
        String[] texts = args.getStringArray("buttonTexts");
        Button first = null;
        for (int i = 0; i < texts.length; i++) {
            final int id = ids[i];
            Button button = new Button(this);
            button.setText(texts[i]);
            button.setAllCaps(false);
            button.setTextColor(cream);
            GradientDrawable face = new GradientDrawable();
            face.setColor(bronze);
            face.setStroke(dp(2), edge);
            face.setCornerRadius(dp(6));
            button.setBackground(face);
            button.setOnClickListener(v -> {
                messageboxSelection[0] = id;
                dialog.dismiss();
            });
            LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(dp(120), dp(44));
            size.setMargins(dp(6), 0, dp(6), 0);
            row.addView(button, size);
            if (first == null) first = button;
        }
        box.addView(row);
        final Button main = first;
        dialog.setOnKeyListener((d, key, event) -> {  // (un joystick: A o B)
            if (main == null || (key != KeyEvent.KEYCODE_BUTTON_A && key != KeyEvent.KEYCODE_BUTTON_B
                    && key != KeyEvent.KEYCODE_ENTER && key != KeyEvent.KEYCODE_ESCAPE)) return false;
            if (event.getAction() == KeyEvent.ACTION_UP) main.performClick();
            return true;
        });
        dialog.setContentView(box);
        Window window = dialog.getWindow();
        if (window != null) {
            window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            window.setLayout((int) (getResources().getDisplayMetrics().widthPixels * .52f), WindowManager.LayoutParams.WRAP_CONTENT);
        }
        dialog.show();
    }

    private int dp(int v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics());
    }

    /** Ajustes -> Licencias (runtime/ui.c show_licenses, por JNI desde el hilo de SDL). */
    public static void showLicenses(int language) {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, LicensesActivity.class).putExtra(EXTRA_LANGUAGE, language));
    }

    public static void showChangelog(int language) {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, LicensesActivity.class)
                .putExtra(EXTRA_LANGUAGE, language).putExtra(LicensesActivity.EXTRA_CHANGELOG, true));
    }

    /** Ajustes -> Comprobar actualizaciones: the newest release on GitHub, offered, never forced. */
    public static void checkUpdates() {
        SDLActivity activity = mSingleton;
        if (activity instanceof GameActivity) {
            final GameActivity g = (GameActivity) activity;
            g.runOnUiThread(() -> UpdateChecker.check(g));
        }
    }

    /** Ajustes -> Importar partida. */
    public static void showSaveImport(int language) {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, SaveImportActivity.class).putExtra(EXTRA_LANGUAGE, language));
    }

    /** Ajustes -> Exportar partida. */
    /** Ajustes -> Gráficos -> Driver de GPU. */
    public static void showDrivers(int language) {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, DriverActivity.class).putExtra(EXTRA_LANGUAGE, language));
    }

    /** Ajustes -> Trucos / Mods: el importador (ImportActivity). */
    public static void importCheats(int language) { startImport(ImportActivity.CHEATS, language); }
    public static void importMod(int language) { startImport(ImportActivity.MOD, language); }
    public static void importDlc(int language) { startImport(ImportActivity.DLC, language); }
    private static void startImport(int kind, int language) {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, ImportActivity.class)
                .putExtra(ImportActivity.KIND, kind).putExtra(EXTRA_LANGUAGE, language));
    }

    public static void showSaveExport(int language) {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, SaveExportActivity.class).putExtra(EXTRA_LANGUAGE, language));
    }

    /** Ajustes -> Nube: copias en JianguoYun (CloudActivity). */
    public static void showCloud(int language) {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, CloudActivity.class).putExtra(EXTRA_LANGUAGE, language));
    }

    /** Ajustes -> Compartir registro. */
    public static void showShareLog(int language) {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, LogShareActivity.class).putExtra(EXTRA_LANGUAGE, language));
    }

    /** El juego se cierra por un error (runtime/platform/android.c): la pantalla para compartir el registro, en su proceso. */
    public static void crashReport(int language) {
        SDLActivity activity = mSingleton;
        if (activity == null) throw new IllegalStateException("crashReport: no activity");
        Intent intent = new Intent(activity, LogShareActivity.class);
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        intent.putExtra(LogShareActivity.EXTRA_CRASH, true);
        intent.putExtra(EXTRA_LANGUAGE, language);
        activity.startActivity(intent);
    }

    /** LAN (runtime/net/ldn.c): sin este permiso, muchos teléfonos descartan por Wi-Fi los paquetes de búsqueda de sala. */
    public static void lanSearch(boolean on) {
        SDLActivity activity = mSingleton;
        if (activity == null) return;
        try {
            synchronized (GameActivity.class) {
                if (lanLock == null) {
                    android.net.wifi.WifiManager wifi = (android.net.wifi.WifiManager) activity.getApplicationContext().getSystemService(WIFI_SERVICE);
                    if (wifi == null) return;
                    lanLock = wifi.createMulticastLock("mhgu-lan");
                    lanLock.setReferenceCounted(false);
                }
                if (on) lanLock.acquire();
                else if (lanLock.isHeld()) lanLock.release();
                Log.i(TAG, "LAN: Wi-Fi broadcasts " + (on ? "on" : "off"));
            }
        } catch (RuntimeException e) {
            Log.w(TAG, "LAN: " + e);
        }
    }
    private static android.net.wifi.WifiManager.MulticastLock lanLock;

    /** Ajustes -> Opciones del menú: la carpeta de archivos de la app (runtime/ui.c chooseFilesFolder). */
    public static void chooseFilesFolder(int language) {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, FilesFolderActivity.class)
                .putExtra(GameActivity.EXTRA_LANGUAGE, language));
    }

    /** Ajustes -> Opciones del menú: volver a la carpeta propia de la app (runtime/ui.c useAppFilesFolder). */
    public static void useAppFilesFolder(int language) {
        SDLActivity activity = mSingleton;
        if (activity != null) activity.startActivity(new Intent(activity, FilesFolderActivity.class)
                .putExtra(FilesFolderActivity.EXTRA_MODE, FilesFolderActivity.MODE_BACK)
                .putExtra(GameActivity.EXTRA_LANGUAGE, language));
    }

    /** Ajustes -> Carpeta del juego. */
    public static void showGameFolder(int language) {
        SDLActivity activity = mSingleton;
        if (activity != null) {
            Intent intent = new Intent(activity, GameFolderActivity.class);
            intent.putExtra(GameFolderActivity.EXTRA_CHANGE, true);
            intent.putExtra(EXTRA_LANGUAGE, language);
            activity.startActivity(intent);
        }
    }

    private static volatile float frameCap;  // (el límite de FPS de los ajustes; 0: aún no se sabe, o sin límite)

    /** El límite de FPS cambió (runtime/ui.c): la pantalla lo sigue. */
    public static void setFrameCap(float fps) {
        frameCap = fps;
        SDLActivity activity = mSingleton;
        if (activity instanceof GameActivity) activity.runOnUiThread(((GameActivity) activity)::pickRefreshRate);
    }

    /**
     * La tasa de refresco más baja que alcanza para el límite de FPS, nunca menos de 60: una pantalla a 120 Hz con el juego
     * a 60 gasta batería y calienta el teléfono sin mostrar nada más. Sin límite conocido, la más alta.
     */
    private void pickRefreshRate() {
        try {
            Display display = Build.VERSION.SDK_INT >= 30 ? getDisplay() : getWindowManager().getDefaultDisplay();
            if (display == null) return;
            Display.Mode current = display.getMode(), best = null, fastest = current;
            float want = frameCap > 0 ? Math.max(frameCap, 60) - .5f : Float.MAX_VALUE;
            for (Display.Mode m : display.getSupportedModes()) {
                if (m.getPhysicalWidth() != current.getPhysicalWidth() || m.getPhysicalHeight() != current.getPhysicalHeight()) continue;
                if (m.getRefreshRate() > fastest.getRefreshRate()) fastest = m;
                if (m.getRefreshRate() >= want && (best == null || m.getRefreshRate() < best.getRefreshRate())) best = m;
            }
            if (best == null) best = fastest;
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.preferredDisplayModeId = best.getModeId();
            lp.preferredRefreshRate = best.getRefreshRate();
            getWindow().setAttributes(lp);
            Log.i(TAG, "display mode " + best.getPhysicalWidth() + "x" + best.getPhysicalHeight() + " @ " + best.getRefreshRate());
        } catch (Exception e) {
            Log.w(TAG, "refresh rate: " + e);
        }
    }

    /** Crea las carpetas del jugador y copia lo que el APK trae para ellas (la lista de pipelines). */
    private void prepareFiles() {
        SaveLayout.prepare(this);  // (old MHGURecomp/save/save_0 -> Saves: before imports and the cloud journal)
        SaveImportActivity.applyPending(this);  // (before the game: Ajustes -> Importar partida)
        CloudCore.applyPending(this);  // (a downloaded cloud save waits for the next start)
        File app = getExternalFilesDir(null);
        if (app == null) app = getFilesDir();
        new File(app, "data").mkdirs();  // (los archivos del juego: no se mueven con la carpeta de archivos)
        File home = FilesFolder.get(this);  // (la elegida por el jugador, o la propia de la app)
        new File(home, "mods").mkdirs();
        new File(home, "cheats").mkdirs();
        copyAsset("pipelines.list", new File(home, "pipelines.list"));
        copyAsset("cjk.ttf", new File(home, "cjk.ttf"));
        prepareForgeAssets();
        // los trucos opcionales del port (comer / beber más rápido): la primera vez, apagados (cheats/_off.txt: el
        // runtime enciende todo truco que encuentra salvo los listados ahí; la pestaña Trucos lo reescribe)
        // (una sola vez: si el jugador lo borra o lo renombra con '_', no vuelve)
        android.content.SharedPreferences prefs = getSharedPreferences("mhgu", MODE_PRIVATE);
        if (!prefs.getBoolean("cheats_eat_installed", false)) {
            File eat = new File(home, "cheats/comer_rapido.txt");
            if (copyAsset("cheats/comer_rapido.txt", eat)) {
                try (OutputStream o = new FileOutputStream(new File(home, "cheats/_off.txt"), true)) {
                    o.write(("\ncomer_rapido.txt\tComer rapido siempre (beber x1.7, carne x1.8)\n"
                            + "comer_rapido.txt\tBeber muy rapido (x2.5)\n").getBytes("UTF-8"));
                    prefs.edit().putBoolean("cheats_eat_installed", true).apply();
                } catch (Exception e) {
                    Log.w(TAG, "cheats/_off.txt: " + e);
                }
            }
        }
    }

    private void prepareForgeAssets() {
        // Built-in defaults live outside the player's mods; their RomFS files still take precedence.
        try {
            String[] files = getAssets().list("forge-v2.0.0");
            if (files == null || files.length == 0) return;
        } catch (java.io.IOException e) {
            Log.w(TAG, "Forge assets: " + e);
            return;
        }
        String root = "forge-v2.0.0/romfs/nativeNX/forge/";
        for (String name : new String[] {"config.ini", "fonts/Roboto-Medium.ttf",
                "shaders/imgui_vert.vsh", "shaders/imgui_frag.fsh", "shaders/compiled/imgui.fbin"}) {
            String asset = root + name;
            File target = new File(getFilesDir(), asset);
            target.getParentFile().mkdirs();
            copyAsset(asset, target);
        }
    }

    private boolean copyAsset(String name, File to) {  // (false: it could not be copied)
        try (InputStream in = getAssets().open(name)) {
            ByteArrayOutputStream data = new ByteArrayOutputStream();
            byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) data.write(buf, 0, n);
            byte[] want = data.toByteArray();
            if (to.exists() && to.length() == want.length) {  // (length alone cannot see same-size stale content)
                byte[] have = new byte[want.length];
                try (InputStream old = new FileInputStream(to)) {
                    int off = 0;
                    while (off < have.length && (n = old.read(have, off, have.length - off)) > 0) off += n;
                    if (off == have.length && Arrays.equals(have, want)) return true;
                }
            }
            try (OutputStream out = new FileOutputStream(to)) {
                out.write(want);
            }
            return true;
        } catch (Exception e) {
            Log.w(TAG, "asset " + name + ": " + e);
            return false;
        }
    }
}
