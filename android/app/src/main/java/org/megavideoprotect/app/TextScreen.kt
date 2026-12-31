package org.megavideoprotect.app

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.layout.*
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.TextButton
import androidx.compose.runtime.*
import kotlinx.coroutines.launch
import org.json.JSONArray
import org.json.JSONObject

private const val EDIT_LIMIT = 2 * 1024 * 1024

private data class DocumentBytes(val initial: ByteArray, val text: String, val editable: Boolean)

private fun loadDocument(id: Long): DocumentBytes? {
    if (id == 0L) return DocumentBytes(byteArrayOf(), "", true)
    val size = CoreBridge.nativeVideoSize(id)
    if (size < 0) return null
    val limit = minOf(size, EDIT_LIMIT.toLong()).toInt()
    val data = ByteArray(limit)
    var offset = 0
    while (offset < limit) {
        val block = CoreBridge.nativeReadRange(id, offset.toLong(), minOf(256 * 1024, limit - offset)) ?: return null
        if (block.isEmpty() || block.size > limit - offset) return null
        block.copyInto(data, offset)
        offset += block.size
    }
    val plain = data.toString(Charsets.UTF_8)
    val complete = size == limit.toLong() && plain.toByteArray().contentEquals(data)
    return DocumentBytes(data, plain, complete)
}

private data class DocumentField(val key: String, val value: String, val secret: Boolean = false)

private fun pointer(key: String) = key.replace("~", "~0").replace("/", "~1")

// Only expose editable controls for documents the phone can reproduce exactly.
// Other schemas must not lose a nested value, template or secret path on save.
private fun decodeFields(text: String): Pair<String, List<DocumentField>>? {
    val root = JSONObject(text)
    if (root.optInt("mvp_record") != 3 || root.length() != 2) return null
    val entries = root.getJSONArray("entries")
    if (entries.length() == 0) return "" to emptyList()
    if (entries.length() != 1) return null
    val entry = entries.getJSONObject(0)
    if (entry.keys().asSequence().any { it !in setOf("body", "secret", "title") }) return null
    val body = entry.getJSONObject("body")
    val secret = entry.optJSONArray("secret") ?: JSONArray()
    val masked = (0 until secret.length()).map { secret.getString(it) }.toSet()
    val fields = body.keys().asSequence().toList().map { key ->
        val value = body.get(key) as? String ?: return null
        DocumentField(key, value, pointer(key) in masked)
    }.toList()
    if (masked.any { path -> fields.none { pointer(it.key) == path } }) return null
    return entry.getString("title") to fields
}

private fun encodeFields(title: String, fields: List<DocumentField>): String {
    require(title.isNotBlank()) { "Give the record a title." }
    val body = JSONObject()
    val masked = JSONArray()
    for (field in fields) {
        require(field.key.isNotBlank() && !body.has(field.key)) { "Each field needs its own name." }
        body.put(field.key, field.value)
        if (field.secret) masked.put(pointer(field.key))
    }
    val entry = JSONObject().put("title", title).put("body", body)
    if (masked.length() > 0) entry.put("secret", masked)
    return JSONObject().put("mvp_record", 3).put("entries", JSONArray().put(entry)).toString()
}

@Composable
fun TextScreen(videoId: Long, name: String, folderId: Long, root: String?, onBack: () -> Unit) {
    val scope = rememberCoroutineScope()
    val creating = videoId == 0L
    val record = creating && name.endsWith(".json")
    var fileName by remember { mutableStateOf(name) }
    var original by remember(videoId) { mutableStateOf<DocumentBytes?>(null) }
    var text by remember(videoId) { mutableStateOf("") }
    var fields by remember(videoId) { mutableStateOf<List<DocumentField>?>(null) }
    var title by remember { mutableStateOf("") }
    var busy by remember { mutableStateOf(false) }
    var dirty by remember { mutableStateOf(false) }
    var failure by remember { mutableStateOf<String?>(null) }
    var discard by remember { mutableStateOf(false) }
    var unsupported by remember { mutableStateOf(false) }
    fun leave() {
        if (busy) return
        if (dirty) discard = true else onBack()
    }
    BackHandler { leave() }
    LaunchedEffect(videoId) {
        val read = withContext(Dispatchers.IO) { runCatching { loadDocument(videoId) }.getOrNull() }
        if (read == null) {
            failure = "Unable to read this document."
            return@LaunchedEffect
        }
        original = read
        if (record) {
            fields = listOf(DocumentField("", ""))
        } else if (read.text.trimStart().startsWith("{") && read.text.contains("\"mvp_record\"")) {
            val decoded = runCatching { decodeFields(read.text) }.getOrNull()
            if (decoded == null) unsupported = true
            else { title = decoded.first; fields = decoded.second }
        } else text = read.text
    }
    val editable = original?.editable == true && !RemoteVault.connected() && root != null && !unsupported
    fun save() {
        val loaded = original ?: return
        val destination = root ?: return
        if (busy || !editable) return
        val label = fileName.trim()
        if (label.isEmpty() || label.contains('/') || label.contains('\\')) {
            failure = "Choose a file name without slashes."
            return
        }
        val bytes = try { (fields?.let { encodeFields(title, it) } ?: text).toByteArray() }
            catch (e: IllegalArgumentException) { failure = e.message; return }
        if (bytes.isEmpty() || bytes.size > EDIT_LIMIT) {
            failure = "The document must contain between 1 byte and 2 MiB."
            return
        }
        busy = true
        scope.launch {
            val result = withContext(Dispatchers.IO) {
                try {
                    CoreBridge.Result.parse(CoreBridge.nativeSaveDocument(videoId, loaded.initial, bytes, label, folderId, destination))
                } catch (_: Exception) { null } finally { bytes.fill(0) }
            }
            busy = false
            if (result?.ok == true) {
                SyncV4Auto.markDirty()
                GalleryCache.loaded = false
                GalleryCache.refreshId++
                onBack()
            } else failure = result?.detail?.ifBlank { result.error } ?: "Could not save the document."
        }
    }
    Column(Modifier.fillMaxSize().background(Mvp.window).systemBarsPadding().imePadding().padding(14.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            TextButton(onClick = ::leave) { Text("Back") }
            Text(fileName, Modifier.weight(1f), maxLines = 1, overflow = TextOverflow.Ellipsis, color = Mvp.title)
            if (editable) TextButton(onClick = ::save, enabled = !busy && (creating || dirty)) {
                Text(if (busy) "Saving…" else "Save")
            }
        }
        MvpError(failure)
        if (discard) {
            MvpTitle("Discard changes?")
            MvpButton("Keep editing", { discard = false }, Modifier.fillMaxWidth())
            MvpButton("Discard", onBack, Modifier.fillMaxWidth())
        } else if (original == null && failure == null) {
            CircularProgressIndicator()
        } else if (unsupported) {
            MvpDescription("This record needs the desktop editor. Its contents remain protected.")
        } else {
            if (creating) MvpInput(fileName, { fileName = it; dirty = true }, "File name")
            val rows = fields
            if (rows == null && editable) {
                OutlinedTextField(text, { text = it; dirty = true }, Modifier.fillMaxWidth().weight(1f),
                    enabled = !busy, placeholder = { Text("Write a note…") },
                    textStyle = androidx.compose.ui.text.TextStyle(color = Mvp.text, fontFamily = FontFamily.Monospace))
            } else if (rows == null) {
                if (original?.editable == false) MvpDescription("Preview only · first 2 MiB or unsupported encoding")
                Text(text, Modifier.verticalScroll(rememberScrollState()), color = Mvp.text, fontFamily = FontFamily.Monospace)
            } else {
                Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    MvpInput(title, { title = it; dirty = true }, "Record title", enabled = editable && !busy)
                    rows.forEachIndexed { index, field ->
                        fun update(value: DocumentField) {
                            fields = rows.toMutableList().apply { set(index, value) }
                            dirty = true
                        }
                        var reveal by remember(index, field.secret) { mutableStateOf(false) }
                        MvpCard(Modifier.fillMaxWidth()) {
                            MvpInput(field.key, { update(field.copy(key = it)) }, "Field name", enabled = editable && !busy)
                            MvpInput(field.value, { update(field.copy(value = it)) }, "Value",
                                isPassword = field.secret && !reveal, enabled = editable && !busy)
                            Row {
                                if (field.secret) TextButton(onClick = { reveal = !reveal }) {
                                    Text(if (reveal) "Hide" else "Reveal")
                                }
                                if (editable) {
                                    TextButton(onClick = { update(field.copy(secret = !field.secret)) }, enabled = !busy) {
                                        Text(if (field.secret) "Make public" else "Mask")
                                    }
                                    TextButton(onClick = {
                                        fields = rows.filterIndexed { i, _ -> i != index }
                                        dirty = true
                                    }, enabled = !busy) { Text("Remove") }
                                }
                            }
                        }
                    }
                    if (editable) MvpButton("Add field", {
                        fields = rows + DocumentField("", "")
                        dirty = true
                    }, Modifier.fillMaxWidth(), enabled = !busy)
                }
            }
        }
    }
}
