// Included beside the DAV adapters so the object transport stays private.
// The desktop uses the same Vault engine, packages, and SQLCipher DB as a local library.
// Only the encrypted catalog and encrypted .vvp packages cross the DAV boundary.
namespace {
RemoteTransfer downloadRemoteFileEx(const NetworkLocation&, const QString&, const QString&, const QString&,
    QIODevice*, QByteArray*, const TransferControl*, const std::function<void(qint64,qint64)>&,const QByteArray&,const std::atomic_bool*);
struct NativeCloud {
    QTemporaryDir directory;
    NetworkLocation remote;
    QString transport;
    std::shared_ptr<core::Vault> vault;
    std::mutex guard;
    QHash<QString, qint64> ids;
    QMap<QString, RemoteEntry> files;
    QSet<QString> published;
    QHash<QByteArray,std::shared_ptr<std::mutex>> packageLocks;
    QByteArray revision;
    QByteArray password;
    QString failure;
    qint64 used{-1}, available{-1};

    ~NativeCloud() {
        if (vault) vault->lock();
        password.fill(0);
    }
    QString local(const QString& path) const { return directory.filePath(path); }
    std::filesystem::path root() const {
#ifdef Q_OS_WIN
        return std::filesystem::path(directory.path().toStdWString());
#else
        return std::filesystem::u8path(directory.path().toStdString());
#endif
    }

    bool fail(const QString& reason) {
        failure = reason;
        return false;
    }

    static QString parent(const QString& path) {
        const auto slash = path.lastIndexOf('/');
        return slash < 0 ? QString() : path.left(slash);
    }
    static QByteArray version(const core::VideoInfo& video) {
        return '"' + QByteArray(reinterpret_cast<const char*>(video.package_sha256.data()), 32).toHex() + '"';
    }
    bool rebuild() {
        auto folders = vault->list_folders();
        auto videos = vault->list_videos();
        if (!folders || !videos) return fail(QObject::tr("The encrypted catalog could not be read."));
        ids.clear();
        files.clear();
        ids.insert({}, 0);
        QHash<qint64,QString> paths;
        paths.insert(0,{});
        auto add = [this,&paths](qint64 id, qint64 folder, const std::string& name, qint64 size,
                                  quint64 time, QByteArray tag) {
            RemoteEntry entry;
            entry.name = QString::fromStdString(name);
            if (!validTransferName(entry.name) || !paths.contains(folder)) return false;
            const auto directoryName = paths.value(folder);
            entry.path = directoryName.isEmpty() ? entry.name : directoryName + "/" + entry.name;
            if (ids.contains(entry.path)) return false;
            entry.directory = id < 0;
            entry.size = size;
            entry.modified = QDateTime::fromSecsSinceEpoch(time, Qt::UTC);
            entry.version = tag;
            ids.insert(entry.path,id);
            files.insert(entry.path,entry);
            if (id < 0) paths.insert(-id, entry.path);
            return true;
        };
        auto& pending = folders.value();
        while (!pending.empty()) {
            const auto before = pending.size();
            for (auto it = pending.begin(); it != pending.end();) {
                if (!paths.contains(it->parent_id)) { ++it; continue; }
                if (!add(-it->id,it->parent_id,it->name,0,it->created_at,{}))
                    return fail(QObject::tr("Invalid or duplicate folder name."));
                it = pending.erase(it);
            }
            if (before == pending.size()) return fail(QObject::tr("Invalid folder tree."));
        }
        for (const auto& file : videos.value()) {
            if (!add(file.id,file.folder_id,file.display_name,file.original_size,file.imported_at,version(file)))
                return fail(QObject::tr("Invalid or duplicate filename."));
        }
        return true;
    }

    bool restoreIndex(QFile& file) {
        if (!file.open(QIODevice::ReadOnly) || file.read(10) != "MVPNATIVE1") return fail(QObject::tr("Invalid vault header."));
        for (const auto& fileName : {"vault.meta","vault.ready","vault.db"}) {
            auto field = file.read(4);
            if (field.size()!=4) return fail(QObject::tr("Incomplete vault header."));
            const auto length = qFromLittleEndian<quint32>(field.constData());
            if (!length || length > file.size()-file.pos() || length > 536870912)
                return fail(QObject::tr("Invalid encrypted catalog size."));
            QFile part(local(fileName));
            if (!part.open(QIODevice::NewOnly | QIODevice::WriteOnly)) return fail(part.errorString());
            auto bytes = file.read(length);
            if (bytes.size()!=length || part.write(bytes)!=length || !part.flush())
                return fail(QObject::tr("Cannot store the encrypted catalog on this PC."));
        }
        return file.atEnd() || fail(QObject::tr("Unexpected vault data."));
    }

    bool open() {
        auto result = core::Vault::open(root(), std::string_view(password.constData(),password.size()));
        if (!result) return fail(QObject::tr("Wrong encryption password or damaged encrypted vault."));
        vault = std::make_shared<core::Vault>(std::move(result.value()));
        return rebuild();
    }

    bool publish(const TransferControl* control=nullptr, const std::function<void(qint64)>& onSent={},
                 qint64 plainBytes=0) {
        auto records = vault->list_videos();
        if (!records) return fail(QObject::tr("Vault locked."));
        vault->lock();
        for (const auto& row : records.value()) {
            const auto path = QString::fromStdString(row.package_relative_path);
            const auto object = path.section('/',-1);
            if (published.contains(object)) continue;
            const auto localPath = local("vault-data/" + path);
            QFile source(localPath);
            if (!source.open(QIODevice::ReadOnly) || !source.size()) return fail(QObject::tr("Missing encrypted package."));
            const auto length=source.size();
            source.close();
            QByteArray receipt;
            const auto upload = createRemote(remote,transport,object,localPath,nullptr,false,{},nullptr,
                control,[&](qint64 sent) {
                    if (onSent) onSent(qint64(plainBytes * (0.1 + 0.89 * double(sent) / length)));
                },&receipt);
            if (!upload.ok) return fail(upload.error);
            if (!receipt.isEmpty()) {
                if (receipt + ".vvp" != object.toLatin1())
                    return fail(QObject::tr("Server checksum mismatch. The previous catalog is still active."));
                published.insert(object);
                continue;
            }
            // Older servers provide no digest. Verify their copy by reading it back.
            QTemporaryFile verified(local("check-XXXXXX"));
            if (!verified.open()) return fail(verified.errorString());
            const auto fetched=downloadRemoteFileEx(remote,transport,object,{},&verified,nullptr,control,{},{},nullptr);
            QCryptographicHash digest(QCryptographicHash::Sha256);
            if (!fetched.ok || !verified.seek(0) || !digest.addData(&verified)
                    || digest.result().toHex()+".vvp"!=object.toLatin1())
                return fail(QObject::tr("The server copy failed verification. The previous catalog is still active."));
            published.insert(object);
        }
        QTemporaryFile index(local("commit-XXXXXX"));
        if (!index.open() || index.write("MVPNATIVE1",10)!=10) return fail(index.errorString());
        for (const auto& name : {"vault.meta","vault.ready","vault.db"}) {
            QFile part(local(name));
            if (!part.open(QIODevice::ReadOnly) || part.size() <= 0 || part.size()>536870912)
                return fail(QObject::tr("Cannot read the encrypted catalog."));
            const auto size = qToLittleEndian<quint32>(part.size());
            if (index.write(reinterpret_cast<const char*>(&size),4)!=4) return fail(index.errorString());
            while (!part.atEnd()) {
                auto block = part.read(1024*1024);
                if (block.isEmpty() || index.write(block)!=block.size()) return fail(QObject::tr("Catalog write failed."));
            }
        }
        if (!index.flush() || !index.seek(0)) return fail(index.errorString());
        QByteArray next;
        QByteArray receipt;
        const auto reply = createRemote(remote,transport,"index.mvp",{},&index,false,revision,&next,control,{},&receipt);
        if (!reply.ok) return fail(reply.error);
        if (next.isEmpty()) return fail(QObject::tr("The server did not confirm the catalog version. Lock and reopen."));
        if (!receipt.isEmpty()) {
            QCryptographicHash sha(QCryptographicHash::Sha256);
            if (!index.seek(0) || !sha.addData(&index) || sha.result().toHex()!=receipt)
                return fail(QObject::tr("Catalog verification failed. Keep your original and reopen the vault."));
            revision=next;
            return open();
        }
        QTemporaryFile check(local("confirm-XXXXXX"));
        if (!check.open()) return fail(check.errorString());
        const auto readback=downloadRemoteFileEx(remote,transport,"index.mvp",{},&check,nullptr,nullptr,{},next,nullptr);
        QCryptographicHash uploaded(QCryptographicHash::Sha256), stored(QCryptographicHash::Sha256);
        if (!readback.ok || !index.seek(0) || !check.seek(0) || !uploaded.addData(&index)
                || !stored.addData(&check) || uploaded.result()!=stored.result())
            return fail(QObject::tr("Catalog verification failed. Keep your original and reopen the vault."));
        revision=next;
        return open();
    }

    bool mount(const RemoteListing& objects, bool initialize) {
        if (!directory.isValid() || !QDir().mkpath(local("vault-data"))) return fail(QObject::tr("No temporary storage."));
        used=objects.used;
        available=objects.available;
        if (objects.entries.isEmpty() && initialize) {
            auto result = core::Vault::create(root(), std::string_view(password.constData(),password.size()));
            if (!result) return fail(QObject::tr("Cannot create the encrypted vault."));
            vault = std::make_shared<core::Vault>(std::move(result.value()));
            return publish();
        }
        const auto find = std::find_if(objects.entries.begin(),objects.entries.end(),
            [](const RemoteEntry& item){return item.path=="index.mvp" && !item.directory;});
        if (find==objects.entries.end() || find->size>537000000)
            return fail(QObject::tr("Missing encrypted catalog. Refusing to overwrite this vault."));
        QFile index(local("index.mvp"));
        const auto fetched = downloadRemoteFileEx(remote,transport,"index.mvp",index.fileName(),nullptr,
            &revision,nullptr,{},find->version,nullptr);
        if (!fetched.ok) return fail(fetched.error);
        if (revision.isEmpty()) return fail(QObject::tr("The server did not supply an index version."));
        if (!restoreIndex(index) || !open()) return false;
        index.close();
        auto videos = vault->list_videos();
        if (!videos) return fail(QObject::tr("Unable to read the encrypted library."));
        for (const auto& file : videos.value()) {
            auto rel = QString::fromStdString(file.package_relative_path);
            auto object = rel.section('/',-1);
            const auto hash = version(file).mid(1,64);
            if (object.toLatin1()!=hash+".vvp" || rel!=object.left(2)+"/"+object.mid(2,2)+"/"+object)
                return fail(QObject::tr("Invalid encrypted object reference."));
            // The catalog already references these objects. Keep uncached files off the upload queue.
            published.insert(object);
        }
        return true;
    }

    RemoteListing list(const QString& path) {
        RemoteListing result;
        std::lock_guard lock(guard);
        result.path=path;
        if (!failure.isEmpty() || !ids.contains(path) || ids.value(path)>0) {
            result.error=failure.isEmpty()?QObject::tr("Folder unavailable."):failure;
            return result;
        }
        result.canManage=true;
        result.used=used;
        result.available=available;
        for (const auto& row : files) if (parent(row.path)==path) result.entries.append(row);
        sortRemoteEntries(result.entries);
        return result;
    }

    QString cachePackage(const QByteArray& tag, const TransferControl* control,
                         const std::function<void(qint64,qint64)>& progress) {
        const auto hash=tag.mid(1,64);
        if (hash.size()!=64 || QByteArray::fromHex(hash).toHex()!=hash)
            return QObject::tr("Invalid encrypted package identifier.");
        const auto object=QString::fromLatin1(hash)+".vvp";
        const auto dest=local("vault-data/"+object.left(2)+"/"+object.mid(2,2)+"/"+object);
        if (QFileInfo::exists(dest)) return {};
        if (!QDir().mkpath(QFileInfo(dest).absolutePath())) return QObject::tr("Cannot create encrypted cache.");
        QTemporaryFile staged(dest+".XXXXXX");
        if (!staged.open()) return staged.errorString();
        const auto get=downloadRemoteFileEx(remote,transport,object,{},&staged,nullptr,control,progress,{},nullptr);
        if (!get.ok) return get.error;
        QCryptographicHash digest(QCryptographicHash::Sha256);
        if (!staged.seek(0) || !digest.addData(&staged) || digest.result().toHex()!=hash)
            return QObject::tr("Encrypted package is corrupt or incomplete.");
        staged.close();
        if (!staged.rename(dest)) return staged.errorString();
        staged.setAutoRemove(false);
        return {};
    }

    RangeRead range(const QString& path,qint64 start,qint64 count,const QByteArray& expected,
                    const TransferControl* control=nullptr,
                    const std::function<void(qint64,qint64)>& progress={}) {
        RangeRead result;
        std::unique_lock lock(guard);
        const auto file=files.value(path);
        if (!failure.isEmpty() || !files.contains(path) || file.directory || start<0 || count<0
                || (!expected.isEmpty() && file.version!=expected)) {
            result.error=QObject::tr("File changed or vault locked. Reopen the vault.");
            return result;
        }
        result.total=file.size;
        result.validator=file.version;
        result.ranged=true;
        result.status=206;
        auto length=std::min<qint64>(count,std::max<qint64>(0,file.size-start));
        if (length>0) {
            // Never hold the vault lock during a network read. Only two reads of
            // the same package need to wait for one another.
            auto& slot=packageLocks[file.version];
            if (!slot) slot=std::make_shared<std::mutex>();
            auto packageLock=slot;
            lock.unlock();
            {
                std::lock_guard fetching(*packageLock);
                result.error=cachePackage(file.version,control,progress);
            }
            if (!result.error.isEmpty()) return result;
            lock.lock();
            if (!failure.isEmpty() || files.value(path).version!=file.version) {
                result.error=QObject::tr("File changed or vault locked. Reopen the vault.");
                return result;
            }
            auto data=vault->read_video_range(ids.value(path),start,length);
            if (!data) { result.error=QObject::tr("Cannot authenticate encrypted file."); return result; }
            result.body=QByteArray(reinterpret_cast<const char*>(data.value().data()),int(data.value().size()));
        }
        result.ok=true;
        return result;
    }

    RemoteTransfer put(const QString& path, const QString& source, QIODevice* input, bool trash,
                       const QByteArray& expected, QByteArray* revisionOut, const TransferControl* control,
                       const std::function<void(qint64)>& onSent) {
        std::lock_guard lock(guard);
        if (!failure.isEmpty()) return {false,false,failure};
        const auto folder=parent(path);
        const auto name=path.section('/',-1);
        const auto id=ids.value(path);
        if (!validTransferName(name) || !ids.contains(folder) || ids.value(folder)>0)
            return {false,false,QObject::tr("Invalid encrypted destination.")};
        qint64 plainBytes=0;
        if (trash) {
            if (!id) return {false,false,QObject::tr("This item no longer exists.")};
            auto done=id<0?vault->remove_folder(-id):vault->remove_video(id);
            if (!done) return {false,false,QObject::tr("Could not remove the encrypted item.")};
        } else if (source.isEmpty() && !input) {
            if (id || !vault->create_folder(-ids.value(folder),name.toStdString()))
                return {false,false,QObject::tr("Cannot create this folder.")};
        } else {
            if (id<0 || (id && expected.isEmpty()) || (!expected.isEmpty() && files.value(path).version!=expected))
                return {false,false,QObject::tr("Already exists or changed. Reopen the file.")};
            QFile localFile(source);
            if (!input) {
                if (!localFile.open(QIODevice::ReadOnly)) return {false,false,localFile.errorString()};
                input=&localFile;
            }
            plainBytes=input->size();
            if (id) {
                if (input->size()>128LL*1024*1024) return {false,false,QObject::tr("Document is too large to edit.")};
                auto data=input->readAll();
                if (data.size()!=input->size() || !vault->replace_video_content(id,
                        {reinterpret_cast<const unsigned char*>(data.constData()),size_t(data.size())},name.toStdString()))
                    return {false,false,QObject::tr("Could not replace the encrypted file.")};
            } else {
                auto stream=vault->begin_stream_import(name.toStdString(), input->size(), -ids.value(folder));
                if (!stream) return {false,false,QObject::tr("Cannot encrypt this file.")};
                while (!input->atEnd()) {
                    if (control && !control->waitIfPaused()) return {false,false,QObject::tr("Canceled.")};
                    const auto chunk=input->read(256*1024);
                    if (chunk.isEmpty() || !stream.value().append({reinterpret_cast<const unsigned char*>(chunk.constData()),size_t(chunk.size())}))
                        return {false,false,QObject::tr("Encrypted import interrupted.")};
                    if (onSent) onSent(input->pos()/10);
                }
                if (!stream.value().commit()) return {false,false,QObject::tr("Could not finish encrypting the file.")};
            }
        }
        if (!publish(control,onSent,plainBytes)) return {false,false,failure};
        if (onSent) onSent(plainBytes);
        if (revisionOut) *revisionOut=files.value(path).version;
        return {true};
    }
};

std::mutex nativeSessionMutex;
QHash<QString,std::shared_ptr<NativeCloud>> nativeSessions;
bool localToken(const QString& password) { return password.startsWith("mvp-local."); }

std::shared_ptr<NativeCloud> localSession(const QString& token) {
    std::lock_guard lock(nativeSessionMutex);
    return nativeSessions.value(token);
}

void dropNativeSession(const QString& token) {
    std::shared_ptr<NativeCloud> state;
    {
        std::lock_guard lock(nativeSessionMutex);
        state=nativeSessions.take(token);
    }
    if (!state) return;
    std::lock_guard lock(state->guard);
    state->failure=QObject::tr("Vault locked.");
    if (state->vault) state->vault->lock();
    state->password.fill(0);
}

RemoteTransfer nativeDownload(const QString& token,const QString& path,const QString& dest,
        QIODevice* sink,QByteArray* version,const TransferControl* control,
        const std::function<void(qint64,qint64)>& report,const QByteArray& expected) {
    auto state=localSession(token);
    if (!state) return {false,false,QObject::tr("Vault locked.")};
    QSaveFile file(dest);
    if (!sink && !file.open(QIODevice::WriteOnly)) return {false,false,file.errorString()};
    qint64 pos=0;
    QByteArray validator=expected;
    bool fetching=false;
    const auto fileSize=state->range(path,0,0,expected).total;
    for (;;) {
        if (control && !control->waitIfPaused()) return {false,false,QObject::tr("Canceled.")};
        const auto chunk=state->range(path,pos,1024*1024,validator,control,
            [&](qint64 done,qint64 total) {
                if (report && total>0) {
                    fetching=true;
                    report(qint64(double(done)/total * 0.90 * fileSize),fileSize);
                }
            });
        if (!chunk.ok) return {false,false,chunk.error};
        validator=chunk.validator;
        if (chunk.body.size() && (sink?sink:static_cast<QIODevice*>(&file))->write(chunk.body)!=chunk.body.size())
            return {false,false,QObject::tr("Could not write decrypted bytes.")};
        pos+=chunk.body.size();
        if (report) report(fetching ? chunk.total-(chunk.total-pos)/10 : pos,chunk.total);
        if (pos>=chunk.total) break;
        if (chunk.body.isEmpty()) return {false,false,QObject::tr("Incomplete encrypted file.")};
    }
    if (!sink && !file.commit()) return {false,false,file.errorString()};
    if (version) *version=validator;
    return {true};
}
RemoteListing nativeList(const QString& password, const QString& path) {
    auto state=localSession(password);
    if (state) return state->list(path);
    RemoteListing result;
    result.error=QObject::tr("Vault locked.");
    return result;
}

RangeRead nativeRange(const QString& token,const QString& path,qint64 start,qint64 size,const QByteArray& version) {
    auto state=localSession(token);
    if (state) return state->range(path,start,size,version);
    RangeRead result;
    result.error=QObject::tr("Vault locked.");
    return result;
}

RemoteTransfer nativePut(const QString& token,const QString& path,const QString& source,QIODevice* input,
        bool trash,const QByteArray& expected,QByteArray* next,const TransferControl* control,
        const std::function<void(qint64)>& sent) {
    auto state=localSession(token);
    if (!state) return {false,false,QObject::tr("Vault locked.")};
    return state->put(path,source,input,trash,expected,next,control,sent);
}
} // namespace

namespace {
// Web Crypto and the desktop share a fixed envelope: salt[16], IV[12],
// AES-256-GCM ciphertext[32], tag[16]. Only the random key opens the native vault.
bool vaultEnvelope(const QByteArray& password, QByteArray& box, QByteArray& secret, bool create) {
    if (create) {
        box.resize(76);
        secret.resize(32);
        if (RAND_bytes(reinterpret_cast<unsigned char*>(box.data()),28)!=1
            || RAND_bytes(reinterpret_cast<unsigned char*>(secret.data()),32)!=1) return false;
    } else {
        if (box.size()!=152) return false;
        const auto raw=QByteArray::fromHex(box);
        if (raw.toHex()!=box) return false;
        box=raw;
        secret.resize(32);
    }
    auto* bytes=reinterpret_cast<unsigned char*>(box.data());
    auto* plain=reinterpret_cast<unsigned char*>(secret.data());
    unsigned char key[32]{};
    std::unique_ptr<EVP_CIPHER_CTX,decltype(&EVP_CIPHER_CTX_free)> ctx(EVP_CIPHER_CTX_new(),EVP_CIPHER_CTX_free);
    const bool ready=ctx && PKCS5_PBKDF2_HMAC(password.constData(),password.size(),bytes,16,
        600000,EVP_sha256(),32,key)==1
        && EVP_CipherInit_ex(ctx.get(),EVP_aes_256_gcm(),nullptr,key,bytes+16,create)==1;
    OPENSSL_cleanse(key,sizeof(key));
    int count=0;
    unsigned char tail[16]{};
    if (!ready || EVP_CipherUpdate(ctx.get(),create?bytes+28:plain,&count,create?plain:bytes+28,32)!=1
        || count!=32 || (!create && EVP_CIPHER_CTX_ctrl(ctx.get(),EVP_CTRL_GCM_SET_TAG,16,bytes+60)!=1)
        || EVP_CipherFinal_ex(ctx.get(),tail,&count)!=1
        || (create && EVP_CIPHER_CTX_ctrl(ctx.get(),EVP_CTRL_GCM_GET_TAG,16,bytes+60)!=1)) {
        secret.fill(0);
        return false;
    }
    if (create) box=box.toHex();
    return true;
}
}

RemoteListing openNativeCloud(const NetworkLocation& location, const QString& account, const QString& key,
                             QByteArray password, bool initialize) {
    RemoteListing out;
    auto state=std::make_shared<NativeCloud>();
    state->remote=location;
    state->transport="mvp-objects."+QString::fromLatin1(
        QJsonDocument(QJsonArray{account,key}).toJson(QJsonDocument::Compact).toBase64());
    if (!state->directory.isValid() || password.isEmpty()) {
        out.error=QObject::tr("Cannot open the local encrypted cache.");
        return out;
    }
    state->password=std::move(password);
    auto objects=listRemoteDirectory(location,{},state->transport);
    if (!objects.error.isEmpty()) return objects;
    if (!objects.nativeObjects) {
        out.error=QObject::tr("The server does not support encrypted storage. Upload blocked.");
        return out;
    }
    if (!objects.keybox.isEmpty()) {
        QByteArray key;
        if (!vaultEnvelope(state->password,objects.keybox,key,false)) {
            out.authRequired=true;
            out.error=QObject::tr("Incorrect vault password or damaged key.");
            return out;
        }
        state->password.fill(0);
        state->password=key.toHex();
        key.fill(0);
        initialize=objects.entries.isEmpty();
    }
    if (objects.entries.isEmpty() && !initialize) {
        out.error=QObject::tr("This vault has no encrypted index.");
        out.nativeObjects=true;
        return out;
    }
    if (initialize && !objects.entries.isEmpty()) {
        out.error=QObject::tr("This vault is already initialized. Reopen it with the original encryption password.");
        return out;
    }
    if (!state->mount(objects,initialize)) {
        out.error=state->failure.isEmpty()?QObject::tr("Could not authenticate the encrypted index."):state->failure;
        return out;
    }
    std::lock_guard lock(nativeSessionMutex);
    out.vaultSession="mvp-local."+QUuid::createUuid().toString(QUuid::WithoutBraces);
    nativeSessions.insert(out.vaultSession,state);
    return out;
}
