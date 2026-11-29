package com.surgetechnologies.surgeplayer;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.ConnectException;
import java.net.HttpURLConnection;
import java.net.MalformedURLException;
import java.net.SocketTimeoutException;
import java.net.URL;
import java.net.UnknownHostException;
import java.net.UnknownServiceException;
import javax.net.ssl.SSLException;

/*
  Blocking HTTP for the engine's network worker thread (Network/HttpClient -> Platform/Android/AndroidHttp.cpp, called through JNI).
  Kept by proguard-rules.pro: nothing on the Java side references it
*/
public final class SurgeHttp {

    public static final class Result {
        public int status;
        public byte[] body;
        public String error; // null on success, the same codes as HttpResponse::Error
    }

    private SurgeHttp() {}

    public static Result request(String method, String url, String[] headers, byte[] body, int timeoutMs, int maxBytes) {
        final Result result = new Result();
        HttpURLConnection connection = null;
        try {
            connection = (HttpURLConnection) new URL(url).openConnection();
            connection.setRequestMethod(method);
            connection.setConnectTimeout(timeoutMs);
            connection.setReadTimeout(timeoutMs);
            connection.setUseCaches(false);
            for (int i = 0; i + 1 < headers.length; i += 2) {
                connection.setRequestProperty(headers[i], headers[i + 1]);
            }

            if (body != null && body.length > 0) {
                connection.setDoOutput(true);
                connection.setFixedLengthStreamingMode(body.length);
                try (OutputStream out = connection.getOutputStream()) {
                    out.write(body);
                }
            }

            result.status = connection.getResponseCode();
            final InputStream stream = result.status >= 400 ? connection.getErrorStream() : connection.getInputStream();
            if (stream != null) {
                try (InputStream in = stream) {
                    final ByteArrayOutputStream bytes = new ByteArrayOutputStream();
                    final byte[] chunk = new byte[16384];
                    int read;
                    while ((read = in.read(chunk)) != -1) {
                        if (bytes.size() + read > maxBytes) {
                            result.error = "too_large";
                            return result;
                        }
                        bytes.write(chunk, 0, read);
                    }
                    result.body = bytes.toByteArray();
                }
            }
        } catch (SocketTimeoutException e) {
            result.error = "timeout";
        } catch (UnknownHostException e) {
            result.error = "dns";
        } catch (ConnectException e) {
            result.error = "connect";
        } catch (SSLException e) {
            result.error = "tls";
        } catch (MalformedURLException e) {
            result.error = "bad_url";
        } catch (UnknownServiceException e) {
            result.error = "cleartext"; // http:// is blocked by Android's default network security config
        } catch (Exception e) {
            result.error = "network";
        } finally {
            if (connection != null) {
                connection.disconnect();
            }
        }
        return result;
    }
}
