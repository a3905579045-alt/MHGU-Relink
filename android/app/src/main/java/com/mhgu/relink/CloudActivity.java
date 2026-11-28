// SPDX-License-Identifier: MIT
// Copyright (c) 2026 MHGU-Relink contributors
package com.mhgu.relink;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.text.InputType;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.InputStream;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

import io.github.mhsave.WebDavClient;

/**
 * Ajustes -> Nube: JianguoYun (坚果云) cloud saves.
 *
 * <p>The server is fixed to {@code https://dav.jianguoyun.com/dav/} and the saves live under
 * {@code /MH存档/MHGU} or {@code /MH存档/MHXX}. Credentials are kept in SharedPreferences and are
 * never logged. An MHXX upload converts the current MHGU save with a 3DS template chosen once by
 * the player; an MHXX download converts the 3DS save back with the current MHGU save.</p>
 *
 * <p>A download is only staged ({@code MHGUCloud/pending}); the live save is never written here.
 * A restart applies it on the next start, exactly like an imported save.</p>
 */
public class CloudActivity extends Activity {
    private static final String PREFS = "mhgu-cloud";
    private static final String PREF_USER = "user";
    private static final String PREF_PASSWORD = "password";
    private static final String PREF_FOLDER = "folder";
    private static final int PICK_TEMPLATE = 71;

    private static final int WINE = Color.rgb(38, 18, 14), PANEL = Color.rgb(26, 12, 9), CREAM = Color.rgb(240, 228, 200);
    private static final int GOLD = Color.rgb(226, 182, 92), BRONZE = Color.rgb(62, 38, 22), EDGE = Color.rgb(196, 150, 70);
    private static final int ALERT = Color.rgb(255, 150, 120);

    private interface Work<T> {
        T run() throws Exception;
    }

    private interface Done<T> {
        String done(T value) throws Exception;
    }

    private boolean es, zh, busy;
    private String folder = CloudCore.FOLDER_MHGU;

    private EditText userField, passwordField;
    private CheckBox reveal;
    private Button folderGu, folderXx, testButton, uploadButton, refreshButton, templateButton, restartButton, backButton;
    private TextView status, listStatus;
    private LinearLayout listBox;
    private final List<Button> fixedButtons = new ArrayList<>();
    private ExecutorService worker;

    // ---- language

    private String t(String en, String esText, String zhText) {
        return zh ? zhText : es ? esText : en;
    }

    // ---- screen construction

    private int dp(int value) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, value, getResources().getDisplayMetrics());
    }

    private TextView text(String value, int size, int color, boolean bold) {
        TextView view = new TextView(this);
        view.setText(value);
        view.setTextSize(TypedValue.COMPLEX_UNIT_SP, size);
        view.setTextColor(color);
        if (bold) view.setTypeface(Typeface.DEFAULT_BOLD);
        return view;
    }

    private GradientDrawable plate(int fill) {
        GradientDrawable drawable = new GradientDrawable();
        drawable.setColor(fill);
        drawable.setStroke(dp(2), EDGE);
        drawable.setCornerRadius(dp(6));
        return drawable;
    }

    private Button button(String label, boolean strong) {
        Button button = new Button(this);
        button.setText(label);
        button.setAllCaps(false);
        button.setTextColor(strong ? GOLD : CREAM);
        button.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        if (strong) button.setTypeface(Typeface.DEFAULT_BOLD);
        button.setBackground(plate(BRONZE));
        button.setPadding(dp(14), 0, dp(14), 0);
        fixedButtons.add(button);
        return button;
    }

    private EditText field(String hint) {
        EditText field = new EditText(this);
        field.setHint(hint);
        field.setHintTextColor(Color.rgb(180, 158, 126));
        field.setTextColor(CREAM);
        field.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        field.setSingleLine(true);
        field.setBackground(plate(PANEL));
        field.setPadding(dp(10), dp(2), dp(10), dp(2));
        return field;
    }

    private LinearLayout actionRow() {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER);
        row.setPadding(0, dp(4), 0, 0);
        return row;
    }

    private void addAction(LinearLayout row, Button button, int widthDp) {
        LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(widthDp > 0 ? dp(widthDp)
                : LinearLayout.LayoutParams.WRAP_CONTENT, dp(44));
        size.setMargins(dp(4), 0, dp(4), 0);
        row.addView(button, size);
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        int language = RecompLanguage.from(this);
        es = language == 1;
        zh = language == 2;
        worker = Executors.newSingleThreadExecutor();

        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(dp(28), dp(8), dp(28), dp(10));

        TextView title = text(t("CLOUD SAVES", "NUBE", "云存档"), 20, GOLD, true);
        title.setGravity(Gravity.CENTER);
        page.addView(title);

        TextView intro = text(t(
                "JianguoYun WebDAV, fixed server dav.jianguoyun.com. Files live in /MH存档/MHGU or /MH存档/MHXX. "
                        + "Uploads never overwrite: every save gets a new name.",
                "JianguoYun WebDAV, servidor fijo dav.jianguoyun.com. Los archivos están en /MH存档/MHGU o /MH存档/MHXX. "
                        + "Subir nunca sobrescribe: cada partida recibe un nombre nuevo.",
                "坚果云 WebDAV，服务器固定为 dav.jianguoyun.com。文件位于 /MH存档/MHGU 或 /MH存档/MHXX。"
                        + "上传不会覆盖：每次都会生成新文件名。"), 13, CREAM, false);
        intro.setGravity(Gravity.CENTER);
        intro.setPadding(0, dp(2), 0, dp(6));
        intro.setLineSpacing(dp(1), 1);
        page.addView(intro);

        // ---- account
        LinearLayout account = new LinearLayout(this);
        account.setOrientation(LinearLayout.VERTICAL);
        account.setBackground(plate(PANEL));
        account.setPadding(dp(12), dp(8), dp(12), dp(8));

        account.addView(text(t("ACCOUNT", "CUENTA", "账号"), 12, GOLD, true));
        userField = field(t("JianguoYun e-mail", "Correo de JianguoYun", "坚果云邮箱"));
        userField.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_EMAIL_ADDRESS);
        account.addView(userField, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(44)));

        account.addView(text(t("PASSWORD", "CONTRASEÑA", "密码"), 12, GOLD, true));
        LinearLayout passwordRow = new LinearLayout(this);
        passwordRow.setOrientation(LinearLayout.HORIZONTAL);
        passwordRow.setGravity(Gravity.CENTER_VERTICAL);
        passwordField = field(t("app password", "contraseña de aplicación", "应用密码"));
        setPasswordReveal(false);
        passwordRow.addView(passwordField, new LinearLayout.LayoutParams(0, dp(44), 1));
        reveal = new CheckBox(this);
        reveal.setText(t("Show", "Ver", "显示"));
        reveal.setTextColor(CREAM);
        reveal.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        reveal.setPadding(dp(8), 0, 0, 0);
        reveal.setOnCheckedChangeListener((button, checked) -> setPasswordReveal(checked));
        passwordRow.addView(reveal);
        account.addView(passwordRow);
        page.addView(account);

        // ---- folder
        LinearLayout folderRow = actionRow();
        folderRow.setGravity(Gravity.CENTER_VERTICAL);
        TextView folderLabel = text(t("GAME", "JUEGO", "游戏"), 13, GOLD, true);
        folderLabel.setPadding(0, 0, dp(8), 0);
        folderRow.addView(folderLabel);
        folderGu = button("MHGU (Switch)", true);
        folderGu.setOnClickListener(v -> selectFolder(CloudCore.FOLDER_MHGU));
        addAction(folderRow, folderGu, 150);
        folderXx = button("MHXX (3DS)", false);
        folderXx.setOnClickListener(v -> selectFolder(CloudCore.FOLDER_MHXX));
        addAction(folderRow, folderXx, 150);
        page.addView(folderRow);
        paintFolder();

        // ---- actions
        LinearLayout actions = actionRow();
        testButton = button(t("Test", "Probar", "测试连接"), true);
        testButton.setOnClickListener(v -> testConnection());
        addAction(actions, testButton, 110);
        uploadButton = button(t("Upload", "Subir", "上传"), true);
        uploadButton.setOnClickListener(v -> upload());
        addAction(actions, uploadButton, 110);
        refreshButton = button(t("Refresh", "Actualizar", "刷新列表"), false);
        refreshButton.setOnClickListener(v -> refresh());
        addAction(actions, refreshButton, 130);
        templateButton = button(t("MHXX template", "Plantilla MHXX", "MHXX 模板"), false);
        templateButton.setOnClickListener(v -> pickTemplate());
        addAction(actions, templateButton, 150);
        page.addView(actions);

        LinearLayout actions2 = actionRow();
        restartButton = button(t("Restart and restore", "Reiniciar y restaurar", "重启并恢复"), true);
        restartButton.setOnClickListener(v -> restart());
        addAction(actions2, restartButton, 190);
        backButton = button(t("Back", "Volver", "返回"), false);
        backButton.setOnClickListener(v -> finish());
        addAction(actions2, backButton, 100);
        page.addView(actions2);

        status = text("", 14, GOLD, false);
        status.setGravity(Gravity.CENTER);
        status.setPadding(0, dp(4), 0, dp(4));
        page.addView(status);

        listStatus = text(t("CLOUD SAVES", "PARTIDAS EN LA NUBE", "云端存档"), 13, GOLD, true);
        listStatus.setPadding(0, dp(2), 0, 0);
        page.addView(listStatus);
        listBox = new LinearLayout(this);
        listBox.setOrientation(LinearLayout.VERTICAL);
        page.addView(listBox);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(page);
        LinearLayout whole = new LinearLayout(this);
        whole.setOrientation(LinearLayout.VERTICAL);
        whole.setBackgroundColor(WINE);
        whole.addView(scroll, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1));
        whole.setOnApplyWindowInsetsListener((v, insets) -> {
            v.setPadding(insets.getSystemWindowInsetLeft(), insets.getSystemWindowInsetTop(),
                    insets.getSystemWindowInsetRight(), insets.getSystemWindowInsetBottom());
            return insets;
        });
        setContentView(whole);

        loadPreferences();
        File home = FilesFolder.get(this);
        if (CloudCore.hasPending(home)) {
            say(t("A downloaded save is waiting. Press Restart and restore to apply it.",
                    "Hay una partida descargada esperando. Pulsa Reiniciar y restaurar.",
                    "有一个下载的存档等待恢复。请按“重启并恢复”。"), false);
        } else {
            say(t("Current save: ", "Partida actual: ", "当前存档：") + SaveLayout.slot(this), false);
        }
        testButton.requestFocus();
    }

    private void setPasswordReveal(boolean visible) {
        int start = passwordField == null ? 0 : passwordField.getSelectionStart();
        int end = passwordField == null ? 0 : passwordField.getSelectionEnd();
        passwordField.setInputType(InputType.TYPE_CLASS_TEXT
                | (visible ? InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD : InputType.TYPE_TEXT_VARIATION_PASSWORD));
        passwordField.setTypeface(Typeface.MONOSPACE);
        if (start >= 0 && end >= 0) passwordField.setSelection(Math.min(start, passwordField.length()),
                Math.min(end, passwordField.length()));
    }

    private void paintFolder() {
        boolean gu = CloudCore.FOLDER_MHGU.equals(folder);
        folderGu.setTextColor(gu ? GOLD : CREAM);
        folderGu.setBackground(plate(gu ? BRONZE : PANEL));
        folderXx.setTextColor(gu ? CREAM : GOLD);
        folderXx.setBackground(plate(gu ? PANEL : BRONZE));
    }

    private void selectFolder(String value) {
        if (busy || value.equals(folder)) return;
        folder = value;
        paintFolder();
        listBox.removeAllViews();
        listStatus.setText(t("CLOUD SAVES", "PARTIDAS EN LA NUBE", "云端存档"));
        persist();
        if (CloudCore.FOLDER_MHXX.equals(folder)) {
            File home = FilesFolder.get(this);
            say(CloudCore.hasTemplate(home)
                            ? t("MHXX selected. Upload converts the current MHGU save with the stored template.",
                                    "MHXX seleccionado. Subir convierte tu partida MHGU con la plantilla guardada.",
                                    "已选择 MHXX。上传时会用已保存的模板把当前 MHGU 存档转换为 3DS 存档。")
                            : t("MHXX selected, but there is no template yet. Choose a 3DS system file first.",
                                    "MHXX seleccionado, pero aún no hay plantilla. Elige antes un archivo system de 3DS.",
                                    "已选择 MHXX，但还没有模板。请先选择一个 3DS 的 system 文件。"),
                    false);
        } else {
            say(t("MHGU selected. Download and upload use the save format directly.",
                    "MHGU seleccionado. Descargar y subir usan el formato directamente.",
                    "已选择 MHGU。下载和上传直接使用该存档格式。"), false);
        }
    }

    // ---- preferences (never logged)

    private void loadPreferences() {
        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        userField.setText(prefs.getString(PREF_USER, ""));
        passwordField.setText(prefs.getString(PREF_PASSWORD, ""));
        String saved = prefs.getString(PREF_FOLDER, CloudCore.FOLDER_MHGU);
        folder = CloudCore.FOLDER_MHXX.equals(saved) ? CloudCore.FOLDER_MHXX : CloudCore.FOLDER_MHGU;
        paintFolder();
    }

    private void persist() {
        if (userField == null || passwordField == null) return;
        getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                .putString(PREF_USER, userField.getText().toString().trim())
                .putString(PREF_PASSWORD, passwordField.getText().toString())
                .putString(PREF_FOLDER, folder)
                .apply();
    }

    private WebDavClient client() {
        // Only called on the UI thread: the worker gets the client as a captured value.
        return new WebDavClient(userField.getText().toString().trim(), passwordField.getText().toString());
    }

    @Override
    protected void onPause() {
        persist();
        super.onPause();
    }

    // ---- operations

    private void say(String message, boolean bad) {
        if (status == null) return;
        status.setTextColor(bad ? ALERT : GOLD);
        status.setText(message);
    }

    private void setBusy(boolean value) {
        busy = value;
        for (Button button : fixedButtons) button.setEnabled(!value);
    }

    private String message(Exception error) {
        if (error instanceof java.net.UnknownHostException) {
            return t("Can't find dav.jianguoyun.com. Check the connection.",
                    "No se encuentra dav.jianguoyun.com. Revisa la conexión.",
                    "无法解析 dav.jianguoyun.com，请检查网络连接。");
        }
        if (error instanceof java.net.SocketTimeoutException) {
            return t("The server took too long. Try again.",
                    "El servidor tardó demasiado. Inténtalo de nuevo.",
                    "服务器超时，请稍后重试。");
        }
        if (error instanceof javax.net.ssl.SSLException) {
            return t("The secure connection failed. Check the device date and network.",
                    "Falló la conexión segura. Revisa la fecha del dispositivo y la red.",
                    "安全连接失败，请检查设备日期和网络。");
        }
        if (error instanceof java.net.ConnectException) {
            return t("Can't connect to the server. Check the network.",
                    "No se puede conectar al servidor. Revisa la red.",
                    "无法连接服务器，请检查网络。");
        }
        String text = error.getMessage();
        if (text == null || text.trim().isEmpty()) text = error.getClass().getSimpleName();
        return text;
    }

    private boolean requireUser() {
        if (!userField.getText().toString().trim().isEmpty()) return true;
        say(t("Enter your JianguoYun e-mail first.", "Escribe primero tu correo de JianguoYun.",
                "请先填写坚果云邮箱。"), true);
        return false;
    }

    private <T> void start(String working, Work<T> work, Done<T> done) {
        if (busy) return;
        persist();
        setBusy(true);
        say(working, false);
        worker.execute(() -> {
            try {
                T value = work.run();
                runOnUiThread(() -> {
                    if (isFinishing() || isDestroyed()) return;
                    String message;
                    try {
                        message = done.done(value);
                    } catch (Exception e) {
                        setBusy(false);
                        say(message(e), true);
                        return;
                    }
                    setBusy(false);
                    say(message, false);
                });
            } catch (Exception e) {
                String text = message(e);
                runOnUiThread(() -> {
                    if (isFinishing() || isDestroyed()) return;
                    setBusy(false);
                    say(text, true);
                });
            }
        });
    }

    private void testConnection() {
        if (!requireUser()) return;
        final WebDavClient client = client();
        start(t("Connecting…", "Conectando...", "正在连接…"), () -> {
            client.test();
            return null;
        }, ignored -> t("Connection OK. The account can use WebDAV.",
                "Conexión correcta. La cuenta puede usar WebDAV.",
                "连接成功，账号可以使用 WebDAV。"));
    }

    private void upload() {
        if (!requireUser()) return;
        final String chosen = folder;
        final WebDavClient client = client();
        start(t("Uploading…", "Subiendo...", "正在上传…"), () -> CloudCore.upload(
                FilesFolder.get(this), SaveLayout.slot(this), chosen, client), name -> {
            if (CloudCore.FOLDER_MHXX.equals(chosen)) {
                return t("Uploaded " + name + " (converted from MHGU to MHXX).",
                        "Subido " + name + " (convertido de MHGU a MHXX).",
                        "已上传 " + name + "（已从 MHGU 转换为 MHXX）。");
            }
            return t("Uploaded " + name + ".", "Subido " + name + ".", "已上传 " + name + "。");
        });
    }

    private void refresh() {
        if (!requireUser()) return;
        final String chosen = folder;
        final WebDavClient client = client();
        start(t("Reading the cloud list…", "Leyendo la lista...", "正在读取云端列表…"),
                () -> client.list(chosen), items -> {
                    showList(items);
                    return items.isEmpty()
                            ? t("No saves in /MH存档/" + chosen + " yet.",
                                    "Aún no hay partidas en /MH存档/" + chosen + ".",
                                    "/MH存档/" + chosen + " 里还没有存档。")
                            : t(items.size() + " save(s).", items.size() + " partida(s).",
                                    "共 " + items.size() + " 个存档。");
                });
    }

    private void download(WebDavClient.Item item) {
        if (busy || !requireUser()) return;
        final String chosen = folder;
        final WebDavClient client = client();
        start(t("Downloading and checking…", "Descargando y revisando...", "正在下载并校验…"), () ->
                CloudCore.download(FilesFolder.get(this), SaveLayout.slot(this), chosen, item.name, client), file ->
                t("Downloaded and staged: " + item.name + ". The current save is unchanged. "
                                + "Press Restart and restore to apply it.",
                        "Descargado y preparado: " + item.name + ". La partida actual no cambió. "
                                + "Pulsa Reiniciar y restaurar para aplicarlo.",
                        "已下载并暂存：" + item.name + "。当前存档未改动。"
                                + "请按“重启并恢复”来应用。"));
    }

    private void showList(List<WebDavClient.Item> items) {
        listBox.removeAllViews();
        if (items.isEmpty()) {
            TextView empty = text(t("Nothing here yet.", "Todavía no hay nada.", "这里还没有存档。"), 13, CREAM, false);
            empty.setPadding(dp(4), dp(4), dp(4), dp(4));
            listBox.addView(empty);
            return;
        }
        for (WebDavClient.Item item : items) {
            LinearLayout row = new LinearLayout(this);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setBackground(plate(PANEL));
            row.setPadding(dp(10), dp(5), dp(10), dp(5));

            LinearLayout labels = new LinearLayout(this);
            labels.setOrientation(LinearLayout.VERTICAL);
            TextView name = text(item.name, 14, CREAM, true);
            name.setSingleLine(true);
            name.setEllipsize(TextUtils.TruncateAt.MIDDLE);
            labels.addView(name);
            TextView detail = text(detail(item), 12, Color.rgb(200, 180, 150), false);
            detail.setSingleLine(true);
            labels.addView(detail);
            row.addView(labels, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));

            Button download = button(t("Download", "Descargar", "下载"), false);
            fixedButtons.remove(download);  // (rebuilt with the list; the busy flag guards clicks)
            download.setOnClickListener(v -> download(item));
            LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(dp(120), dp(42));
            size.setMargins(dp(8), 0, 0, 0);
            row.addView(download, size);

            LinearLayout.LayoutParams margin = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            margin.setMargins(0, dp(3), 0, dp(3));
            listBox.addView(row, margin);
        }
    }

    private String detail(WebDavClient.Item item) {
        String date = item.modifiedAt > 0
                ? new SimpleDateFormat("yyyy-MM-dd HH:mm", Locale.US).format(new Date(item.modifiedAt))
                : item.modified;
        String size = item.size > 0
                ? String.format(Locale.ROOT, "%.2f MB", item.size / (1024.0 * 1024.0))
                : "";
        if (date == null || date.isEmpty()) return size;
        return size.isEmpty() ? date : date + " · " + size;
    }

    private void pickTemplate() {
        if (busy) return;
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        try {
            startActivityForResult(intent, PICK_TEMPLATE);
        } catch (ActivityNotFoundException e) {
            say(t("This device has no file picker.", "Este dispositivo no tiene selector de archivos.",
                    "此设备没有可用的文件选择器。"), true);
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != PICK_TEMPLATE || resultCode != RESULT_OK || data == null || data.getData() == null) return;
        final Uri uri = data.getData();
        start(t("Checking the MHXX template…", "Revisando la plantilla MHXX...", "正在检查 MHXX 模板…"), () -> {
            try (InputStream in = getContentResolver().openInputStream(uri)) {
                CloudCore.importTemplate(FilesFolder.get(this), in);
            }
            return null;
        }, ignored -> t("MHXX template saved (4,726,152 bytes). Uploading in MHXX converts the current save.",
                "Plantilla MHXX guardada (4.726.152 bytes). Subir en MHXX convierte la partida actual.",
                "已保存 MHXX 模板（4,726,152 字节）。在 MHXX 中上传时会转换当前存档。"));
    }

    private void restart() {
        if (busy) return;
        File home = FilesFolder.get(this);
        if (!CloudCore.hasPending(home)) {
            say(t("There is no staged save to restore.", "No hay una partida preparada para restaurar.",
                    "没有等待恢复的存档。"), true);
            return;
        }
        say(t("Restarting…", "Reiniciando...", "正在重启…"), false);
        Intent intent = new Intent(this, PhoenixActivity.class);
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        intent.putExtra(PhoenixActivity.EXTRA_PID, Process.myPid());
        startActivity(intent);
        new Handler(Looper.getMainLooper()).postDelayed(() -> Process.killProcess(Process.myPid()), 200);
    }

    @Override
    protected void onDestroy() {
        if (worker != null) worker.shutdownNow();
        super.onDestroy();
    }
}
