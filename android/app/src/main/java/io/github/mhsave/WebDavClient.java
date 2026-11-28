/* SPDX-License-Identifier: GPL-3.0-or-later. MHGU Relink cloud saves. */
package io.github.mhsave;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.concurrent.TimeUnit;

import javax.xml.parsers.DocumentBuilder;
import javax.xml.parsers.DocumentBuilderFactory;

import okhttp3.Credentials;
import okhttp3.HttpUrl;
import okhttp3.MediaType;
import okhttp3.OkHttpClient;
import okhttp3.Request;
import okhttp3.RequestBody;
import okhttp3.Response;

import org.w3c.dom.Document;
import org.w3c.dom.Element;
import org.w3c.dom.NodeList;
import org.xml.sax.SAXException;

/**
 * Minimal WebDAV client for Jianguo Yun (Nutstore), the storage used by the reference MHGU CLOUD app.
 * The server and the save folder are fixed; only the account and the app password come from the player.
 * All requests are plain HTTPS with Basic auth, redirects are refused so the credentials cannot be replayed
 * to another host, and every response body is capped.
 */
public final class WebDavClient {
    public static final String SERVER = "https://dav.jianguoyun.com/dav/";
    public static final String ROOT = "/MH存档";
    public static final String MHGU = "MHGU";
    private static final MediaType ZIP = MediaType.get("application/zip");
    private static final MediaType XML = MediaType.get("application/xml; charset=utf-8");
    private static final int MAX_XML = 2 * 1024 * 1024;
    private static final int MAX_SMALL = 64 * 1024;

    private final HttpUrl base;
    private final String auth;
    private final String folder;
    private final OkHttpClient http = new OkHttpClient.Builder()
            .connectTimeout(15, TimeUnit.SECONDS)
            .readTimeout(120, TimeUnit.SECONDS)
            .writeTimeout(120, TimeUnit.SECONDS)
            .callTimeout(180, TimeUnit.SECONDS)
            .followRedirects(false)
            .followSslRedirects(false)
            .build();

    public WebDavClient(String user, String password, String root) throws IOException {
        base = HttpUrl.get(SERVER);
        if (user == null || user.trim().isEmpty() || user.contains(":") || password == null || password.isEmpty()) {
            throw new IOException("enter the Jianguo Yun email and app password");
        }
        auth = Credentials.basic(user.trim(), password, StandardCharsets.UTF_8);
        folder = path(root) + "/" + MHGU;
    }

    /** A cloud file or folder. */
    public static final class Item {
        public final String name, path, modified;
        public final long size;
        public final boolean directory;

        Item(String name, String path, String modified, long size, boolean directory) {
            this.name = name;
            this.path = path;
            this.modified = modified;
            this.size = size;
            this.directory = directory;
        }
    }

    private static final class Result {
        final int code;
        final byte[] data;

        Result(int code, byte[] data) {
            this.code = code;
            this.data = data;
        }
    }

    public List<Item> test() throws Exception {
        return list("");
    }

    /** Lists the fixed MHGU folder (absent folder = empty list). */
    public List<Item> archives() throws Exception {
        List<Item> files = new ArrayList<>();
        for (Item item : list(folder, true)) {
            if (!item.directory && item.name.toLowerCase(Locale.ROOT).endsWith(".zip")) files.add(item);
        }
        Collections.sort(files, (a, b) -> b.name.compareTo(a.name));
        return files;
    }

    public byte[] download(Item item) throws Exception {
        if (item == null || item.directory) throw new IOException("that cloud item is not a file");
        filename(item.name);
        Item expected = selected(item.name);
        if (!expected.path.equals(item.path)) throw new IOException("the cloud path does not match the file name");
        if (item.size > SaveArchive.MAX_ZIP) throw new IOException("the cloud ZIP is larger than 16 MB");
        Result r = request("GET", url(expected.path, false), null, SaveArchive.MAX_ZIP);
        success(r, 200);
        return r.data;
    }

    /**
     * Uploads a ZIP under {@code name}, creating the folders if needed. A same-named file is never replaced:
     * it is checked with PROPFIND first and the PUT also sends If-None-Match. The stored bytes are then read
     * back and compared before the upload is reported as done.
     */
    public String upload(String name, byte[] data) throws Exception {
        filename(name);
        if (data == null || data.length > SaveArchive.MAX_ZIP) throw new IOException("the ZIP is larger than 16 MB");
        ensureDirectory();
        Item item = selected(name);
        for (Item old : list(folder)) {
            if (old.name.equals(name)) throw new IOException("the cloud already has a file with that name; it is never overwritten");
        }
        Result r = request("PUT", url(item.path, false), data, MAX_SMALL, "If-None-Match", "*");
        success(r, 201, 204);
        if (!Arrays.equals(data, download(item))) {
            throw new IOException("the upload was accepted but reads back differently; do not restore from it");
        }
        return item.path;
    }

    /** Creates {@code /MH存档/MHGU} one level at a time, keeping any folder that already exists. */
    public void ensureDirectory() throws Exception {
        String parent = "";
        for (String part : folder.split("/")) {
            if (part.isEmpty()) continue;
            boolean found = false;
            for (Item item : list(parent)) {
                if (item.name.equals(part)) {
                    if (!item.directory) throw new IOException("a cloud file has the folder's name: " + part);
                    found = true;
                }
            }
            parent += "/" + part;
            if (!found) {
                Result r = request("MKCOL", url(parent, true), new byte[0], MAX_SMALL);
                success(r, 201);
            }
        }
    }

    private Item selected(String name) throws IOException {
        filename(name);
        return new Item(name, folder + "/" + name, "", 0, false);
    }

    private List<Item> list(String path) throws Exception {
        return list(path, false);
    }

    private List<Item> list(String targetPath, boolean missingIsEmpty) throws Exception {
        String xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                + "<d:propfind xmlns:d=\"DAV:\"><d:prop><d:resourcetype/><d:getcontentlength/>"
                + "<d:getlastmodified/></d:prop></d:propfind>";
        HttpUrl target = url(targetPath, true);
        Result r = request("PROPFIND", target, xml.getBytes(StandardCharsets.UTF_8), MAX_XML, "Depth", "1");
        if (r.code == 404 && missingIsEmpty) return new ArrayList<>();
        success(r, 207);
        String content = new String(r.data, StandardCharsets.UTF_8);
        if (content.indexOf('\0') >= 0 || content.toUpperCase(Locale.ROOT).contains("<!DOCTYPE")
                || content.toUpperCase(Locale.ROOT).contains("<!ENTITY")) {
            throw new IOException("the cloud folder listing is not safe XML");
        }
        DocumentBuilderFactory factory = DocumentBuilderFactory.newInstance();
        factory.setNamespaceAware(true);
        factory.setExpandEntityReferences(false);
        DocumentBuilder builder = factory.newDocumentBuilder();
        builder.setEntityResolver((publicId, systemId) -> {
            throw new SAXException("External entity rejected");
        });
        Document doc = builder.parse(new ByteArrayInputStream(r.data));
        if (!"multistatus".equals(doc.getDocumentElement().getLocalName())
                || !"DAV:".equals(doc.getDocumentElement().getNamespaceURI())) {
            throw new IOException("the cloud did not return a folder listing");
        }
        NodeList responses = doc.getElementsByTagNameNS("DAV:", "response");
        if (responses.getLength() >= 750) {
            throw new IOException("this cloud folder reached the listing limit; move old backups to another folder");
        }
        List<Item> items = new ArrayList<>();
        Set<String> seen = new HashSet<>();
        String parent = target.uri().getPath();
        for (int i = 0; i < responses.getLength(); i++) {
            Element response = (Element) responses.item(i);
            HttpUrl href = target.resolve(text(response, "href"));
            if (href == null || !href.scheme().equals(base.scheme()) || !href.host().equals(base.host())
                    || href.port() != base.port() || href.query() != null || href.fragment() != null) {
                throw new IOException("the cloud listing contains an unexpected address");
            }
            String decoded = href.uri().getPath();
            if (decoded.equals(parent) || (decoded + "/").equals(parent)) continue;
            if (!decoded.startsWith(parent)) throw new IOException("the cloud listing points outside the folder");
            String name = decoded.substring(parent.length()).replaceAll("/$", "");
            filename(name);
            if (!seen.add(name)) throw new IOException("the cloud returned the same entry twice");
            Element prop = null;
            NodeList stats = response.getElementsByTagNameNS("DAV:", "propstat");
            for (int j = 0; j < stats.getLength(); j++) {
                Element ps = (Element) stats.item(j);
                if (text(ps, "status").matches("HTTP/\\S+ 200(?: .*)?")) {
                    NodeList props = ps.getElementsByTagNameNS("DAV:", "prop");
                    if (props.getLength() > 0) prop = (Element) props.item(0);
                }
            }
            if (prop == null) throw new IOException("part of the cloud folder could not be read; check its permissions");
            String size = text(prop, "getcontentlength");
            long length;
            try {
                length = size.isEmpty() ? 0 : Long.parseLong(size);
            } catch (NumberFormatException e) {
                throw new IOException("the cloud returned an invalid file size", e);
            }
            if (length < 0) throw new IOException("the cloud returned an invalid file size");
            items.add(new Item(name, targetPath + "/" + name, text(prop, "getlastmodified"), length,
                    prop.getElementsByTagNameNS("DAV:", "collection").getLength() > 0));
        }
        return items;
    }

    private Result request(String method, HttpUrl url, byte[] body, int limit, String... headers) throws Exception {
        Request.Builder builder = new Request.Builder().url(url)
                .header("Authorization", auth)
                .header("Accept-Encoding", "identity");
        for (int i = 0; i < headers.length; i += 2) builder.header(headers[i], headers[i + 1]);
        RequestBody payload = body == null ? null : RequestBody.create(body, method.equals("PUT") ? ZIP : XML);
        builder.method(method, payload);
        try (Response response = http.newCall(builder.build()).execute()) {
            int code = response.code();
            if (code == 401) throw new IOException("wrong account or app password; use a Jianguo Yun app password");
            if (code == 403) throw new IOException("Jianguo Yun refused access; check the app password's permissions");
            if (code == 429) throw new IOException("too many requests; try again later");
            if (code == 507) throw new IOException("the Jianguo Yun account has no space or traffic left");
            if (code >= 300 && code < 400) throw new IOException("the cloud tried to redirect; the request was stopped");
            if (response.body() == null) return new Result(code, new byte[0]);
            if (response.body().contentLength() > limit) throw new IOException("the cloud response is too large");
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            try (InputStream in = response.body().byteStream()) {
                byte[] buffer = new byte[32768];
                int n;
                while ((n = in.read(buffer)) != -1) {
                    if (out.size() + n > limit) throw new IOException("the cloud response is too large");
                    out.write(buffer, 0, n);
                }
            }
            return new Result(code, out.toByteArray());
        }
    }

    private static void success(Result r, int... accepted) throws IOException {
        for (int code : accepted) if (code == r.code) return;
        if (r.code == 412) throw new IOException("the cloud already has a file with that name; it is never overwritten");
        throw new IOException("cloud request failed (HTTP " + r.code + "); check the network and the account quota");
    }

    private static String text(Element element, String name) {
        NodeList nodes = element.getElementsByTagNameNS("DAV:", name);
        return nodes.getLength() == 0 ? "" : nodes.item(0).getTextContent();
    }

    private static HttpUrl url(HttpUrl base, String path, boolean directory) {
        HttpUrl.Builder builder = base.newBuilder();
        for (String part : path.split("/")) if (!part.isEmpty()) builder.addPathSegment(part);
        if (directory) builder.addPathSegment("");
        return builder.build();
    }

    private HttpUrl url(String path, boolean directory) {
        return url(base, path, directory);
    }

    /** Validates a cloud folder path: absolute, one normal path segment per part. */
    static String path(String value) throws IOException {
        if (value == null || value.trim().isEmpty()) throw new IOException("the cloud folder is empty");
        String s = value.trim();
        if (!s.startsWith("/")) throw new IOException("the cloud folder must start with /");
        for (String part : s.split("/")) if (!part.isEmpty()) filename(part);
        String normalized = s.replaceAll("/+", "/").replaceAll("/+$", "");
        if (normalized.isEmpty() || normalized.equals("/")) throw new IOException("the cloud folder is invalid");
        return normalized;
    }

    private static void filename(String name) throws IOException {
        if (name == null || name.isEmpty() || name.equals(".") || name.equals("..")) {
            throw new IOException("invalid cloud file name");
        }
        for (int i = 0; i < name.length(); i++) {
            char c = name.charAt(i);
            if (c < ' ' || c == 127 || c == '/' || c == '\\') throw new IOException("invalid cloud file name");
        }
    }
}
