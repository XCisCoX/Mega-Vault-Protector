"""Self-contained management page for encrypted stores. No third-party scripts."""
from html import escape
if __package__:
    from . import management as mg
else:
    import management as mg


def render(handler, records, size):
    cfg = handler.config
    used = handler.used_bytes() + handler.server.reserved_bytes
    limit = cfg["quota_bytes"]
    percent = min(100, used * 100 / limit) if limit else 0
    free = f"{size(max(0, limit - used))} free" if limit else "Unlimited"
    form = f'<form method="post" action="{mg.PANEL}"><input type="hidden" name="csrf" value="{cfg["csrf"]}">'
    active, archived, dialogs = [], [], []
    for key, record in sorted(records.items(), key=lambda pair: pair[1]["name"].casefold()):
        name = escape(record["name"])
        root = mg.scope(cfg, key)["root"]
        amount = size(handler.used_bytes(root))
        start = form + f'<input type="hidden" name="id" value="{key}">'
        if record.get("removed"):
            archived.append(f"""<article>{ICON}<div><strong>{name}</strong><small>{amount}</small></div>
            {start}<button name="action" value="restore-vault">Restore vault</button></form></article>""")
            continue
        status = "Encrypted" if (root / "index.mvp").exists() else "Ready for first unlock"
        active.append(f"""<article>{ICON}<div><strong>{name}</strong><small>{status}</small></div>
        <span class="bytes">{amount}</span><button data-open="edit-{key}" aria-label="Manage {name}">Manage</button></article>""")
        dialogs.append(f"""<dialog id="edit-{key}"><h2>Manage {name}</h2>
        {start}<label>Vault name<input name="name" value="{name}" maxlength="80" required></label>
        <footer><button type="button" data-close>Cancel</button><button class="primary" name="action" value="rename">Save name</button></footer></form>
        <hr><h3>Archive vault</h3><p>Hides this vault from Network. Files still use {amount} of storage. You can restore it from Archived.</p>
        {start}<input type="hidden" name="confirm" value="yes"><button class="warn" name="action" value="remove">Archive {name}</button></form></dialog>""")
    return f"""<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
    <title>Mega Vault · Vault manager</title><style>{STYLE}</style></head>
    <body><header><div><b class="brand">{ICON}Mega Vault</b><span>{escape(handler.user)}</span></div></header>
    <main><aside><nav><a href="#vaults" aria-current="page">Vaults <b>{len(active)}</b></a>
    <a href="#archived">Archived <b>{len(archived)}</b></a><a href="#storage">Storage</a></nav>
    <div class="meter"><small>Server storage</small><strong>{size(used)} used</strong>
    <div class="track"><div style="width:{percent:.3f}%"></div></div><small>{free}</small></div></aside>
    <section id="vaults"><div class="heading"><h1>Vaults</h1><button class="primary" data-open="create">＋ New vault</button></div>
    <p>Open encrypted files in the Windows app under Network.</p>
    <input type="search" placeholder="Search vaults" aria-label="Search vaults" id="search">
    <div class="list">{''.join(active)}</div>
    <p id="empty" {'hidden' if active else ''}>No active vaults. Create one or restore an archived vault.</p></section>
    <section id="archived" hidden><h1>Archived</h1><p>Restoring a vault makes it available in Network with its original password.</p>
    <div class="list">{''.join(archived) or '<p>No archived vaults.</p>'}</div></section>
    <section id="storage" hidden><h1>Storage</h1><p>{size(used)} of {size(limit) if limit else 'unlimited storage'} used · {handler.server.active_uploads} active uploads</p>
    <div class="card">{form}<label>Storage limit (GB)<input type="number" name="limit" min="1" max="1000000" required value="{limit//10**9 or ''}"></label>
    <label class="toggle"><input type="checkbox" name="uploads" {'checked' if cfg['writable'] else ''}>Allow uploads</label>
    <p>Archived vaults count toward this limit.</p><button class="primary" name="action" value="save">Save changes</button></form></div></section></main>
    <dialog id="create"><h2>New vault</h2>{form}<input type="hidden" name="mode" value="wrapped"><input type="hidden" name="keybox">
    <label>Vault name<input name="name" maxlength="80" required placeholder="Personal"></label>
    <label>Vault password<input id="secret" type="password" minlength="12" required autocomplete="new-password" placeholder="At least 12 characters"></label>
    <label>Confirm password<input id="repeat" type="password" required autocomplete="new-password"></label>
    <p>Use a unique password. Save it somewhere safe. The server cannot reset it.</p><p role="alert"></p>
    <footer><button type="button" data-close>Cancel</button><button class="primary" name="action" value="create">Create vault</button></footer></form></dialog>
    {''.join(dialogs)}<script nonce="{cfg['csrf']}">{SCRIPT}</script></body></html>"""


ICON = """<svg aria-hidden="true" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7">
<rect x="3" y="3" width="18" height="18" rx="4"/><circle cx="12" cy="12" r="4"/><path d="M12 5v3m0 8v3M5 12h3m8 0h3"/></svg>"""

SCRIPT = """
function navigate(){
  const page = ['#archived','#storage'].includes(location.hash) ? location.hash : '#vaults';
  for(const section of document.querySelectorAll('section')) section.hidden = '#'+section.id !== page;
  for(const a of document.querySelectorAll('nav a')) a.setAttribute('aria-current',a.hash===page?'page':'false');
}
addEventListener('hashchange',navigate);
navigate();
for(const button of document.querySelectorAll('[data-open]'))
  button.onclick=()=>document.getElementById(button.dataset.open).showModal();
for(const button of document.querySelectorAll('[data-close]'))
  button.onclick=()=>button.closest('dialog').close();
const search=document.querySelector('#search');
search.oninput=()=>{
  let count=0;
  for(const row of document.querySelectorAll('#vaults article')){
    row.hidden=!row.querySelector('strong').textContent.toLowerCase().includes(search.value.trim().toLowerCase());
    if(!row.hidden) count++;
  }
  const empty=document.querySelector('#empty');
  empty.hidden=count>0;
  empty.textContent=search.value.trim()?'No matching vaults.':'No active vaults. Create one or restore an archived vault.';
};
const modal=document.querySelector('#create'), form=modal.querySelector('form');
const secret=document.querySelector('#secret'), repeat=document.querySelector('#repeat');
const alertBox=form.querySelector('[role=alert]');
modal.onclose=()=>{form.reset();alertBox.textContent=''};
form.onsubmit=async event=>{
  event.preventDefault();
  if(secret.value!==repeat.value){alertBox.textContent='Passwords do not match.';return}
  if(!crypto.subtle){alertBox.textContent='Use HTTPS or create this vault in the Windows app.';return}
  const submit=form.querySelector('[value=create]');
  if(submit.disabled)return;
  submit.disabled=true;
  alertBox.textContent='Creating vault…';
  const bytes=new TextEncoder();
  const raw=crypto.getRandomValues(new Uint8Array(32));
  try{
    const salt=crypto.getRandomValues(new Uint8Array(16)), iv=crypto.getRandomValues(new Uint8Array(12));
    const input=await crypto.subtle.importKey('raw',bytes.encode(secret.value),'PBKDF2',false,['deriveKey']);
    const key=await crypto.subtle.deriveKey({name:'PBKDF2',hash:'SHA-256',iterations:600000,salt},input,
      {name:'AES-GCM',length:256},false,['encrypt']);
    const data=await crypto.subtle.encrypt({name:'AES-GCM',iv},key,raw);
    if(!modal.open)return;
    form.elements.keybox.value=[...salt,...iv,...new Uint8Array(data)].map(b=>b.toString(16).padStart(2,'0')).join('');
    secret.value=repeat.value='';
    const action=document.createElement('input');
    action.type='hidden';action.name='action';action.value='create';form.append(action);
    form.submit();
  }catch{alertBox.textContent='Could not protect the key. Try the Windows app.'}
  finally{raw.fill(0);submit.disabled=false}
};
"""

STYLE = """
:root{font:15px/1.5 'Segoe UI',system-ui,sans-serif;color:#1d263d;background:#f5f7fb;--line:#dde3ef;--muted:#59667f;--panel:white;--accent:#4655c7;--tint:#e6ebff}
*{box-sizing:border-box}body,h1,h2,h3,p,form{margin:0}[hidden]{display:none!important}
body{background:radial-gradient(ellipse at 0 0,#788afa18,transparent 60%);min-height:100vh}
header{background:var(--panel);border-bottom:1px solid var(--line)}
header>div,main{max-width:1120px;margin:auto;padding:0 4vw}
header>div,.brand,.heading,nav a,footer,article,.toggle{display:flex;align-items:center;gap:12px}
header>div,.heading,nav a{justify-content:space-between}header>div{height:72px;color:var(--muted)}
.brand{font-size:19px;letter-spacing:-.6px;color:var(--accent)}
main{display:grid;grid-template-columns:210px minmax(0,1fr);gap:5vw;padding-top:48px;padding-bottom:48px}
aside{display:flex;flex-direction:column;gap:30px}nav a{color:var(--muted);border-radius:10px;padding:11px 14px;text-decoration:none;font-weight:600;margin:3px 0}
nav a:hover,nav a[aria-current=page]{background:var(--tint);color:var(--accent)}
nav b{font-size:13px}h1{font-size:32px;letter-spacing:-1.2px}h2{font-size:23px;letter-spacing:-.7px}p,small{color:var(--muted);margin:6px 0 20px}
small{display:block;font-size:13px;margin:3px 0}strong{font-size:16px;font-weight:600}
.meter{padding:0 14px}.track{background:var(--line);height:7px;margin:12px 0;border-radius:6px;overflow:hidden}.track div{background:var(--accent);height:100%}
.list,.card{background:var(--panel);border:1px solid var(--line);border-radius:16px;box-shadow:0 6px 24px #24325706;overflow:hidden}
.list:empty{display:none}.card,.list>p{padding:24px}article{padding:18px 20px;gap:18px}article+article{border-top:1px solid var(--line)}
article>div{flex:1;min-width:0}article svg{color:var(--accent);background:var(--tint);padding:11px;border-radius:13px;width:46px;height:46px}
article small{margin:0}.bytes{color:var(--muted);font-size:14px;font-variant-numeric:tabular-nums}
input,button{font:inherit;border:1px solid var(--line);padding:10px 14px;border-radius:10px;background:var(--panel);color:inherit}
input:not([type=checkbox]){width:100%;display:block;margin:6px 0 16px}input[type=checkbox]{width:18px;height:18px;accent-color:var(--accent)}
button{cursor:pointer;font-weight:600;font-size:14px}button:hover{background:var(--tint)}button:disabled{opacity:.6}
.primary{background:#4857cc;color:white;border-color:transparent}.primary:hover{background:#3844ae}
:focus-visible{outline:3px solid #8b9dfb;outline-offset:2px}dialog{border:1px solid var(--line);padding:26px;color:inherit;background:var(--panel);border-radius:20px;width:min(440px,94vw);box-shadow:0 24px 80px #0e193744}
dialog::backdrop{background:#11192e66;backdrop-filter:blur(6px)}dialog h2{margin-bottom:18px}label{font-size:14px;font-weight:600}footer{justify-content:flex-end;margin-top:20px}
hr{border:0;border-top:1px solid var(--line);margin:24px 0}.warn,[role=alert]{color:#bc394a}strong,h2,button{overflow-wrap:anywhere}
@media(prefers-color-scheme:dark){:root{color-scheme:dark;color:#f2f4ff;background:#111421;--panel:#1c2030;--line:#33394c;--muted:#abb5cd;--accent:#a8b5ff;--tint:#303858}.warn,[role=alert]{color:#ff9f9f}}
@media(max-width:720px){main{display:block;padding-top:14px}nav{display:flex;justify-content:space-between;gap:4px}nav a{padding:9px;gap:6px}.meter{display:none}aside{margin-bottom:20px}article{flex-wrap:wrap;padding:14px;gap:10px}.bytes{display:none}h1{font-size:26px}header>div{height:58px}article svg{width:36px;height:36px;padding:7px}}
"""

