package org.megavideoprotect.app

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.IOException
import javax.crypto.AEADBadTagException
import javax.net.ssl.SSLException

/** All credentials and listing state are bound to this unlocked composition. */
@Composable
internal fun ManagedCloud(onLocal: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val prefs = remember { context.getSharedPreferences("dav-servers", 0) }
    var endpoint by remember { mutableStateOf(prefs.getString("host", "").orEmpty()) }
    var account by remember { mutableStateOf("") }
    var password by remember { mutableStateOf("") }
    var session by remember { mutableStateOf<WebDavLibrary?>(null) }
    var catalog by remember { mutableStateOf<List<ManagedVault>>(emptyList()) }
    var selected by remember { mutableStateOf<ManagedVault?>(null) }
    var secret by remember { mutableStateOf("") }
    var view by remember { mutableStateOf<CloudIndex?>(null) }
    var directory by remember { mutableStateOf(0L) }
    var verify by remember { mutableStateOf<VerifyServer?>(null) }
    var waiting by remember { mutableStateOf(false) }
    var message by remember { mutableStateOf<String?>(null) }
    var request by remember { mutableStateOf(0L) }
    var query by remember { mutableStateOf("") }

    fun leaveVault() {
        ++request
        waiting = false
        selected = null
        view = null
        directory = 0L
        secret = ""
        query = ""
        message = null
    }

    DisposableEffect(Unit) {
        onDispose {
            ++request
            session?.close()
            session = null
            secret = ""
            password = ""
        }
    }

    fun load(action: suspend () -> Unit) {
        if (waiting) return
        val id = ++request
        waiting = true
        message = null
        scope.launch {
            try { action() }
            catch (e: CancellationException) { throw e }
            catch (failure: Exception) {
                if (id != request) return@launch
                when (failure) {
                    is VerifyServer -> verify = failure
                    is AEADBadTagException -> message = "The vault password did not open this vault."
                    is SSLException -> message = "The certificate changed, expired or could not be verified."
                    is IOException -> message = failure.message ?: "Server unavailable."
                    is IllegalArgumentException -> message = failure.message ?: "Check the server address."
                    else -> message = "Could not read the server response."
                }
            } finally { if (id == request) waiting = false }
        }
    }

    fun signIn(approval: VerifyServer? = null) = load {
        val server = withContext(Dispatchers.IO) {
            WebDavLibrary.connect(endpoint, account.trim(), password, approval)
        }
        try {
            val names = withContext(Dispatchers.IO) { server.catalog() }
            session?.close()
            catalog = names
            session = server
            password = ""
            prefs.edit().putString("host", server.address.toString()).apply()
        } finally {
            if (session !== server) server.close()
        }
    }

    fun goBack() {
        when {
            verify != null -> verify = null
            directory != 0L -> directory = view?.folders?.find { it.id == directory }?.parentId ?: 0L
            selected != null -> leaveVault()
            else -> onLocal()
        }
    }
    BackHandler { goBack() }
    WindowOverlay(onDismissRequest = ::goBack, properties = androidx.compose.ui.window.DialogProperties(
        usePlatformDefaultWidth = false, decorFitsSystemWindows = false,
    )) {
        Column(Modifier.fillMaxSize().background(Mvp.window).systemBarsPadding().imePadding()) {
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                TextButton(onClick = ::goBack) { Text("Back") }
                Text(selected?.name ?: "Cloud vaults", Modifier.weight(1f), maxLines = 1,
                    color = Mvp.title, fontSize = 18.sp, fontWeight = FontWeight.SemiBold)
                TextButton(onClick = onLocal) { Text("Local vault") }
            }
            if (waiting) androidx.compose.material3.LinearProgressIndicator(Modifier.fillMaxWidth())
            MvpError(message, Modifier.padding(horizontal = 12.dp))
            val connection = session
            val chosen = selected
            val listing = view
            val challenge = verify
            if (challenge != null) {
                Column(Modifier.padding(18.dp).verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    MvpTitle("This site is unverified")
                    MvpDescription(challenge.endpoint)
                    Text("SHA-256
" + challenge.fingerprint.chunked(24).joinToString("
"),
                        fontFamily = FontFamily.Monospace, color = Mvp.text, fontSize = 13.sp)
                    MvpDescription("Continue only after matching this fingerprint with the server administrator. Approval lasts until you disconnect.")
                    MvpButton("No", { verify = null }, Modifier.fillMaxWidth())
                    MvpButton("Yes, connect", { verify = null; signIn(challenge) }, Modifier.fillMaxWidth())
                }
            } else if (connection == null) {
                Column(Modifier.fillMaxWidth().padding(16.dp).verticalScroll(rememberScrollState()),
                    verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    MvpTitle("Connect to server")
                    MvpInput(endpoint, { endpoint = it }, "https://server", enabled = !waiting)
                    MvpInput(account, { account = it }, "Account", enabled = !waiting)
                    MvpInput(password, { password = it }, "Account password", isPassword = true, enabled = !waiting)
                    MvpButton("Connect", { signIn() }, Modifier.fillMaxWidth(), primary = true, enabled = !waiting)
                }
            } else if (chosen != null && listing == null) {
                Column(Modifier.padding(16.dp).verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    MvpDescription(if (chosen.encrypted) "The vault password unlocks the encrypted catalog on this device."
                        else "This legacy share checks the vault password on the server.")
                    MvpInput(secret, { secret = it }, "Vault password", isPassword = true, enabled = !waiting)
                    MvpButton("Unlock", {
                        val phrase = secret
                        val id = request + 1
                        load {
                            val result = withContext(Dispatchers.IO) { connection.open(chosen, phrase, context.cacheDir) }
                            if (request == id) { view = result; secret = "" }
                        }
                    }, Modifier.fillMaxWidth(), primary = true, enabled = !waiting && secret.isNotEmpty())
                }
            } else {
                Row(Modifier.fillMaxWidth().padding(horizontal = 12.dp), verticalAlignment = Alignment.CenterVertically) {
                    Text(connection.address.host, Modifier.weight(1f), color = Mvp.description)
                    if (chosen != null) TextButton(onClick = ::leaveVault) { Text("All vaults") }
                    else TextButton(onClick = { load {
                        catalog = withContext(Dispatchers.IO) { connection.catalog() }
                    } }, enabled = !waiting) { Text("Refresh") }
                    TextButton(onClick = {
                        leaveVault()
                        connection.close()
                        session = null
                        catalog = emptyList()
                    }) { Text("Sign out") }
                }
                MvpInput(query, { query = it }, "Search this location", modifier = Modifier.padding(horizontal = 12.dp))
                if (listing == null && catalog.isEmpty()) MvpDescription("There are no vaults on this server.")
                if (listing != null) MvpDescription(listing.folders.find { it.id == directory }?.name ?: "Vault root")
                LazyColumn(Modifier.weight(1f)) {
                    if (listing == null) {
                        items(catalog.filter { it.name.contains(query, ignoreCase = true) }, key = { it.key }) { vault ->
                            CloudRow(vault.name, if (vault.encrypted) "Encrypted vault" else "Managed vault") {
                                selected = vault
                                query = ""
                            }
                        }
                    } else {
                        items(listing.folders.filter { it.parentId == directory && it.name.contains(query, true) }) { folder ->
                            CloudRow(folder.name, "Folder") { directory = folder.id; query = "" }
                        }
                        items(listing.files.filter { it.parent == directory && it.title.contains(query, true) }) { file ->
                            CloudRow(file.title, android.text.format.Formatter.formatFileSize(context, file.size))
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun CloudRow(name: String, kind: String, open: (() -> Unit)? = null) {
    Row(Modifier.fillMaxWidth().then(if (open == null) Modifier else Modifier.clickable(onClick = open))
        .padding(horizontal = 16.dp, vertical = 14.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(name, Modifier.weight(1f), color = Mvp.title, maxLines = 2)
        Text(kind, color = Mvp.description, fontSize = 12.sp)
    }
}
