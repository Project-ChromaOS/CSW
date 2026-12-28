package com.pocketnt.app;

import android.content.Context;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;

/** A file from its maker's site. It is there under its name only when it is whole. */
final class Download {
    interface Progress {
        /** False to give up. `all` is 0 where the server does not say. */
        boolean at(long done, long all);
    }

    private Download() { }

    /** Not for the main thread. sha256 is null for a file that is always the newest. */
    static void get(Context ctx, String address, String sha256, File to, Progress progress) throws IOException {
        File part = new File(to.getPath() + ".part");
        HttpURLConnection c = (HttpURLConnection) new URL(address).openConnection();
        try {
            c.setRequestProperty("User-Agent", "PocketNT");
            c.setConnectTimeout(20000);
            c.setReadTimeout(30000);
            if (c.getResponseCode() != 200) throw new IOException(new URL(address).getHost() + ": " + c.getResponseCode());
            long all = Math.max(c.getContentLengthLong(), 0), done = 0;
            MessageDigest sum = MessageDigest.getInstance("SHA-256");
            try (InputStream in = c.getInputStream(); OutputStream out = new FileOutputStream(part)) {
                byte[] b = new byte[1 << 16];
                for (int n; (n = in.read(b)) > 0; ) {
                    out.write(b, 0, n);
                    sum.update(b, 0, n);
                    done += n;
                    if (!progress.at(done, all)) throw new IOException("cancelled");
                }
            }
            StringBuilder hex = new StringBuilder();
            for (byte x : sum.digest()) hex.append(String.format("%02x", x));
            if ((all > 0 && done != all) || (sha256 != null && !sha256.contentEquals(hex)))
                throw new IOException(ctx.getString(R.string.program_broken));
            if (!part.renameTo(to)) throw new IOException("rename " + part);
        } catch (NoSuchAlgorithmException e) {
            throw new IOException(e);
        } finally {
            part.delete();
            c.disconnect();
        }
    }
}
