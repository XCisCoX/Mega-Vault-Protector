package org.megavideoprotect.app

import android.util.Base64
import android.util.Xml
import okhttp3.Credentials
import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import org.json.JSONArray
import org.json.JSONObject
import org.xmlpull.v1.XmlPullParser
import java.io.DataInputStream
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.security.MessageDigest
import java.security.cert.CertificateException
import java.security.cert.X509Certificate
import java.util.concurrent.TimeUnit
import javax.crypto.Cipher
import javax.crypto.SecretKeyFactory
import javax.crypto.spec.GCMParameterSpec
import javax.crypto.spec.PBEKeySpec
import javax.crypto.spec.SecretKeySpec
import javax.net.ssl.SSLContext
import javax.net.ssl.SSLException
import javax.net.ssl.X509TrustManager

internal data class ManagedVault(val key: String, val name: String, val encrypted: Boolean)
internal data class CloudFile(val title: String, val parent: Long, val size: Long)
internal data class CloudIndex(val folders: List<FolderEntry>, val files: List<CloudFile>)

internal class VerifyServer(val endpoint: String, val fingerprint: String) : IOException("Verify this certificate")
private fun X509Certificate.sha256(): String =
    MessageDigest.getInstance("SHA-256").digest(encoded).joinToString(":") { "%02X".format(it) }

/** Optional exception is scoped to exactly one host, port and certificate for this session. */
private class ExactCertificate(val host: String, val port: Int, val expected: String?) : X509TrustManager {
    var observed: String? = null
    override fun checkClientTrusted(chain: Array<X509Certificate>, type: String) = throw CertificateException()
    override fun getAcceptedIssuers() = emptyArray<X509Certificate>()
    override fun checkServerTrusted(chain: Array<X509Certificate>, type: String) {
        val leaf = chain.firstOrNull() ?: throw CertificateException()
        leaf.checkValidity()
        val digest = leaf.sha256()
        observed = digest
        if (digest != expected) throw CertificateException("Certificate approval required")
    }
}

private fun catalogKey(password: String, box: String): String {
    if (box.isEmpty()) return password
    require(box.matches(Regex("[0-9a-f]{152}"))) { "Invalid encrypted vault envelope." }
    val bytes = ByteArray(76) { box.substring(it * 2, it * 2 + 2).toInt(16).toByte() }
    val input = PBEKeySpec(password.toCharArray(), bytes.copyOfRange(0, 16), 600000, 256)
    val key = try { SecretKeyFactory.getInstance("PBKDF2WithHmacSHA256").generateSecret(input).encoded }
        finally { input.clearPassword() }
    try {
        val aes = Cipher.getInstance("AES/GCM/NoPadding")
        aes.init(Cipher.DECRYPT_MODE, SecretKeySpec(key, "AES"), GCMParameterSpec(128, bytes, 16, 12))
        val plain = aes.doFinal(bytes, 28, 48)
        return try { plain.joinToString("") { "%02x".format(it) } } finally { plain.fill(0) }
    } finally { key.fill(0) }
}

private fun DataInputStream.restoreIndex(dir: File) {
    val header = ByteArray(10)
    readFully(header)
    require(header.decodeToString() == "MVPNATIVE1") { "Unrecognized encrypted catalog." }
    val chunk = ByteArray(128 * 1024)
    var remaining = 537000000
    for (file in listOf("vault.meta", "vault.ready", "vault.db")) {
        var length = Integer.reverseBytes(readInt())
        require(length in 1..remaining) { "Invalid catalog size." }
        remaining -= length
        File(dir, file).outputStream().use { output ->
            while (length > 0) {
                val amount = minOf(length, chunk.size)
                readFully(chunk, 0, amount)
                output.write(chunk, 0, amount)
                length -= amount
            }
        }
    }
    require(read() < 0) { "Unexpected data after catalog." }
}

private fun readProperties(input: InputStream): Map<String, String> {
    val xml = Xml.newPullParser()
    xml.setFeature(XmlPullParser.FEATURE_PROCESS_DOCDECL, false)
    xml.setInput(input, "UTF-8")
    val values = mutableMapOf<String, String>()
    while (xml.next() != XmlPullParser.END_DOCUMENT) {
        if (xml.eventType == XmlPullParser.START_TAG && xml.namespace == "urn:mega-vault" &&
            xml.name in setOf("vaults", "sealed", "objects", "keybox", "session")) {
            val key = xml.name
            values[key] = xml.nextText()
        }
    }
    return values
}

/** The managed DAV catalog is independent from the PC QR and relay sync sessions. */
internal class WebDavLibrary private constructor(
    val address: HttpUrl, private val user: String, private val password: String, private val client: OkHttpClient,
) : AutoCloseable {
    companion object {
        private fun builder() = ProxyTransport.builder(AppProxy.routeForRequest())
            .followRedirects(false).followSslRedirects(false)
            .connectTimeout(15, TimeUnit.SECONDS).readTimeout(45, TimeUnit.SECONDS)

        private fun pinned(address: HttpUrl, trust: ExactCertificate): OkHttpClient {
            val ssl = SSLContext.getInstance("TLS")
            ssl.init(null, arrayOf(trust), null)
            return builder().sslSocketFactory(ssl.socketFactory, trust)
                .hostnameVerifier { host, session ->
                    host == address.host && session.peerPort == address.port &&
                        (session.peerCertificates.firstOrNull() as? X509Certificate)?.sha256() == trust.expected
                }.build()
        }

        fun connect(endpoint: String, user: String, password: String, accepted: VerifyServer?): WebDavLibrary {
            val url = endpoint.trim().let { if ("://" in it) it else "https://$it" }.toHttpUrl()
            require(url.isHttps && url.username.isEmpty() && url.password.isEmpty() &&
                url.encodedPath == "/" && url.query == null && url.fragment == null) { "Use the server HTTPS address only." }
            require(user.isNotBlank() && ':' !in user && password.isNotEmpty()) { "Enter the server user and password." }
            val verified = accepted?.takeIf { it.endpoint == url.toString() }
            if (verified != null) {
                val trust = ExactCertificate(url.host, url.port, verified.fingerprint)
                return WebDavLibrary(url, user, password, pinned(url, trust))
            }
            val client = builder().build()
            try {
                // An unauthenticated probe precedes any certificate exception.
                client.newCall(Request.Builder().url(url).method("OPTIONS", null).build()).execute().close()
            } catch (tls: SSLException) {
                client.connectionPool.evictAll()
                val probe = ExactCertificate(url.host, url.port, null)
                val diagnostic = pinned(url, probe)
                try {
                    diagnostic.newCall(Request.Builder().url(url).method("OPTIONS", null).build()).execute().close()
                } catch (_: SSLException) {
                    probe.observed?.let { throw VerifyServer(url.toString(), it) }
                } finally { diagnostic.connectionPool.evictAll() }
                throw tls
            }
            return WebDavLibrary(url, user, password, client)
        }
    }

    private fun request(method: String, path: String, token: String): Response {
        val target = address.newBuilder().apply { if (path.isNotEmpty()) addPathSegment(path) }.build()
        val request = Request.Builder().url(target).method(method, null)
            .header("Authorization", Credentials.basic(user, token, Charsets.UTF_8))
            .header("Depth", "1").build()
        val reply = client.newCall(request).execute()
        if (reply.code == (if (method == "PROPFIND") 207 else 200)) return reply
        reply.close()
        throw IOException(when (reply.code) {
            401 -> "Sign-in failed. Check the server account."
            403 -> "Vault password or permission denied."
            404 -> "Vault catalog not found."
            409, 412 -> "The vault changed. Refresh and try again."
            else -> "Server returned HTTP ${reply.code}."
        })
    }

    private fun properties(token: String) = request("PROPFIND", "", token).use { response ->
        readProperties(requireNotNull(response.body).byteStream())
    }

    fun catalog(): List<ManagedVault> {
        val data = properties(password)
        val names = JSONObject(data["vaults"] ?: error("This server does not advertise managed vaults."))
        val sealed = JSONArray(data["sealed"] ?: "[]")
        val keys = (0 until sealed.length()).map { sealed.getString(it) }.toSet()
        return names.keys().asSequence().map { ManagedVault(it, names.getString(it), it in keys) }
            .sortedBy { it.name.lowercase() }.toList()
    }

    private fun token(prefix: String, vararg parts: String): String {
        val array = JSONArray()
        parts.forEach { array.put(it) }
        return prefix + Base64.encodeToString(array.toString().toByteArray(), Base64.NO_WRAP)
    }

    fun open(vault: ManagedVault, secret: String, cache: File): CloudIndex {
        require(secret.isNotEmpty()) { "Enter the vault password." }
        if (!vault.encrypted) {
            val session = properties(token("mvp-unlock.", password, vault.key, secret))["session"]
                ?: error("This server did not return a vault session.")
            return browse(session)
        }
        val transport = token("mvp-objects.", password, vault.key)
        val info = properties(transport)
        require(info["objects"] == "native-v1") { "Encrypted storage is unavailable." }
        val key = catalogKey(secret, info["keybox"].orEmpty())
        val dir = java.nio.file.Files.createTempDirectory(cache.toPath(), "dav-index-").toFile()
        try {
            request("GET", "index.mvp", transport).use { response ->
                DataInputStream(requireNotNull(response.body).byteStream().buffered()).use { it.restoreIndex(dir) }
            }
            val result = JSONObject(CoreBridge.nativeCloudCatalog(dir.absolutePath, key))
            require(result.optBoolean("ok")) { "Check the vault password and encrypted catalog." }
            val files = result.getJSONArray("files")
            return CloudIndex(Json.folders(result.getJSONArray("folders").toString()),
                List(files.length()) { index ->
                    val file = files.getJSONObject(index)
                    CloudFile(file.getString("name"), file.getLong("folderId"), file.getLong("size"))
                })
        } finally { dir.deleteRecursively() }
    }

    private fun browse(session: String): CloudIndex {
        val xml = Xml.newPullParser()
        val folders = mutableListOf<FolderEntry>()
        val files = mutableListOf<CloudFile>()
        var href = ""
        var directory = false
        var bytes = 0L
        request("PROPFIND", "", session).use { result ->
            xml.setFeature(XmlPullParser.FEATURE_PROCESS_DOCDECL, false)
            xml.setInput(requireNotNull(result.body).byteStream(), "UTF-8")
            while (xml.next() != XmlPullParser.END_DOCUMENT) {
                if (xml.eventType != XmlPullParser.START_TAG && xml.eventType != XmlPullParser.END_TAG) continue
                if (xml.namespace != "DAV:") continue
                if (xml.eventType == XmlPullParser.START_TAG) {
                    when (xml.name) {
                        "response" -> { href = ""; directory = false; bytes = 0 }
                        "href" -> href = android.net.Uri.parse(xml.nextText()).path.orEmpty().trim('/')
                        "collection" -> directory = true
                        "getcontentlength" -> bytes = xml.nextText().toLongOrNull() ?: 0L
                    }
                } else if (xml.eventType == XmlPullParser.END_TAG && xml.name == "response" && href.isNotEmpty()) {
                    if (directory) folders.add(FolderEntry(folders.size + 1L, 0L, href))
                    else files.add(CloudFile(href, 0L, bytes))
                }
            }
        }
        return CloudIndex(folders, files)
    }

    override fun close() {
        client.dispatcher.cancelAll()
        client.connectionPool.evictAll()
    }
}
