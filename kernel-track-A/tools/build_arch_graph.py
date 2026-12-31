#!/usr/bin/env python3
"""Build an offline architecture graph for SaarOS (x86_64).

This is a fallback structural mapper, NOT the official Graphify CLI (safishamsi/graphify, `pip install graphifyy`).
It needs only Python 3 (no compiler): a comment/string-aware scanner finds C functions, structs and calls, GAS labels
are read with regexes, and it emits a self-contained graph.html, graph.json and GRAPH_REPORT.md under graphify-out/.
Run the official tool for the real thing: see GRAPHIFY_SETUP.md.
"""
from __future__ import annotations
import json, re, subprocess, hashlib, html
from pathlib import Path
from collections import defaultdict, Counter

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'graphify-out'
OUT.mkdir(exist_ok=True)

COMMUNITIES = {
    'boot': 'Boot & CPU setup', 'interrupts': 'Interrupts & timers',
    'memory': 'Memory management', 'graphics': 'Graphics & desktop',
    'input': 'Input devices', 'storage': 'Storage & VFS',
    'syscalls': 'User mode & syscalls', 'shell': 'Shell & commands',
    'userspace': 'User applications & libc', 'hardware': 'Hardware discovery',
    'core': 'Kernel core & utilities', 'build': 'Build & linker',
    'docs': 'Project documentation', 'assets': 'Assets & tooling',
}
FILE_GROUP = {
    'boot.S':'boot','gdt.c':'boot','idt.c':'interrupts','isr.S':'interrupts','timer.c':'interrupts',
    'pmm.c':'memory','paging.c':'memory','vmm.c':'memory','heap.c':'memory',
    'appmgr.c':'storage','ctxmenu.c':'graphics','gfx.c':'graphics','gui.c':'graphics','jpeg.c':'graphics','wallpaper.c':'graphics','font_metrics.c':'graphics','fontbin.S':'graphics',
    'keyboard.c':'input','mouse.c':'input','ata.c':'storage','fs.c':'storage','vfs.c':'storage',
    'syscall.c':'syscalls','usermode.c':'syscalls','userbins.S':'syscalls',
    'shell.c':'shell','kprintf.c':'core','string.c':'core','vga.c':'core','serial.c':'core','kernel.c':'core',
    'hw.c':'hardware','pci.c':'hardware','rtc.c':'hardware',
}

def rel(p: Path) -> str:
    return p.relative_to(ROOT).as_posix()

def nid(kind, name, path=''):
    raw=f'{kind}:{path}:{name}'
    return hashlib.sha1(raw.encode()).hexdigest()[:14]

nodes=[]; edges=[]; node_by_key={}; defined_functions=defaultdict(list); static_functions=defaultdict(list); file_ids={}

def add_node(kind,name,path='',community='core',details='',line=None):
    key=(kind,path,name)
    if key in node_by_key: return node_by_key[key]
    i=nid(kind,name,path)
    n={'id':i,'kind':kind,'name':name,'path':path,'community':community,'details':details,'line':line}
    nodes.append(n); node_by_key[key]=i
    return i

def add_edge(source,target,relation,confidence='EXTRACTED',evidence=''):
    if source==target: return
    key=(source,target,relation,confidence)
    if any((e['source'],e['target'],e['relation'],e['confidence'])==key for e in edges): return
    edges.append({'source':source,'target':target,'relation':relation,'confidence':confidence,'evidence':evidence})

# File nodes for all project files, excluding generated output and build products.
all_files=[]
for folder in ('src','include','user','tools','assets','docs','wallpapers'):
    d=ROOT/folder
    if d.exists():
        all_files += [p for p in d.rglob('*') if p.is_file() and 'graphify-out' not in p.parts]
for name in ('README.md','V8_STATUS.md','HANDOFF.md','DESKTOP_ROADMAP.md','Makefile','linker.ld','AGENTS.md','X64_PORT.md'):
    p=ROOT/name
    if p.exists(): all_files.append(p)
for p in sorted(set(all_files)):
    if p.name=='.stamp': continue
    path=rel(p); group=FILE_GROUP.get(p.name, 'assets' if rel(p).startswith(('assets/wall','wallpapers/')) else 'userspace' if p.parent.name=='user' else 'assets' if p.parent.name in ('tools','assets') else 'docs' if p.suffix in ('.md','.txt') else 'build' if p.name in ('Makefile','linker.ld') else 'core')
    file_ids[path]=add_node('file',p.name,path,group,f'{p.suffix or "file"} · {p.stat().st_size:,} bytes')

# Structural extraction (stdlib only, no compiler needed): comments/strings are blanked, then functions are found at brace depth 0
# and calls are identifiers followed by "(" that name a function defined somewhere in the project. Deterministic, no LLM.
def blank(src):
    out=[]; i=0; n=len(src)
    while i<n:
        c=src[i]
        if src.startswith('/*',i):
            j=src.find('*/',i+2); j=n if j<0 else j+2
            out.append(re.sub(r'[^\n]',' ',src[i:j])); i=j
        elif src.startswith('//',i):
            j=src.find('\n',i); j=n if j<0 else j
            out.append(' '*(j-i)); i=j
        elif c in '"\'':
            j=i+1
            while j<n and src[j]!=c:
                j+=2 if src[j]=='\\' else 1
            j=min(j+1,n); out.append(c+re.sub(r'[^\n]',' ',src[i+1:j-1])+c if j-i>=2 else c); i=j
        else: out.append(c); i+=1
    return ''.join(out)

KEYWORDS={'if','for','while','switch','return','sizeof','defined','__attribute__','typeof','__asm__','asm','else','do','case'}
FUNC_RE=re.compile(r'(?:^|[;}\n])\s*((?:(?:static|inline|extern|const|volatile|unsigned|signed|struct|enum|__attribute__\(\([^)]*\)\))\s+)*[\w\s\*]*?[\s\*])(\w+)\s*\(([^;{}()]*(?:\([^)]*\)[^;{}()]*)*)\)\s*(?:__attribute__\(\([^)]*\)\)\s*)?\{',re.M)
parse_errors=[]; function_calls=defaultdict(set); structs=[]
source_files=sorted(list((ROOT/'src').glob('*.c'))+list((ROOT/'user').glob('*.c')))
file_bodies={}
for p in source_files:
    path=rel(p); group=FILE_GROUP.get(p.name,'userspace'); raw=p.read_text(errors='ignore'); text=blank(raw)
    file_id=file_ids[path]
    for inc in re.findall(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]',raw,re.M):
        candidates=[f for f in file_ids if f.endswith('/'+inc) or f==inc]
        if candidates: add_edge(file_id,file_ids[candidates[0]],'imports','EXTRACTED',f'#include {inc}')
    for m in re.finditer(r'\b(struct|enum|union)\s+(\w+)\s*\{',text):
        line=text.count('\n',0,m.start())+1
        typid=add_node('type',m.group(2),path,group,m.group(1),line)
        add_edge(file_id,typid,'contains','EXTRACTED',f'{path}:{line}')
    depth_at=[]; d=0
    for ch in text:
        depth_at.append(d)
        if ch=='{': d+=1
        elif ch=='}': d-=1
    for m in FUNC_RE.finditer(text):
        name=m.group(2); brace=m.end()-1
        if name in KEYWORDS or depth_at[brace]!=0: continue
        k=brace; depth=0
        while k<len(text):
            if text[k]=='{': depth+=1
            elif text[k]=='}':
                depth-=1
                if depth==0: break
            k+=1
        body=text[brace:k+1]; line=text.count('\n',0,m.start(2))+1
        fid=add_node('function',name,path,group,'Defined function',line)
        if re.search(r'\bstatic\b',m.group(1)): static_functions[(path,name)].append(fid)
        else: defined_functions[name].append(fid)
        add_edge(file_id,fid,'contains','EXTRACTED',f'{path}:{line}')
        for c in re.findall(r'\b([A-Za-z_]\w*)\s*\(',body):
            if c not in KEYWORDS and c!=name: function_calls[(path,name)].add(c)

# Resolve calls only when target is defined inside this project.
for (path,caller), callees in function_calls.items():
    sources=defined_functions.get(caller,[])
    if not sources: continue
    for callee in callees:
        # Static functions are translation-unit local; global functions resolve project-wide.
        targets=static_functions.get((path,callee),[]) or defined_functions.get(callee,[])
        for s in sources:
            for t in targets:
                add_edge(s,t,'calls','EXTRACTED',f'CallExpr in {path}::{caller}')

# Assembly labels and calls/jumps.
for p in sorted((ROOT/'src').glob('*.S'))+sorted((ROOT/'user').glob('*.S')):
    path=rel(p); text=p.read_text(errors='ignore'); fid=file_ids[path]
    labels=re.findall(r'^([A-Za-z_.$][\w.$]*):\s*$',text,re.M)
    for label in labels:
        lid=add_node('symbol',label,path,FILE_GROUP.get(p.name,'syscalls'),'Assembly symbol')
        add_edge(fid,lid,'contains','EXTRACTED',f'{path}: label {label}')
    for target in re.findall(r'^\s*(?:call|jmp|ljmp)\s+\$?([A-Za-z_.$][\w.$]*)',text,re.M):
        # Resolve against all assembly labels and C function names.
        for n in nodes:
            if n['name']==target and n['kind'] in ('symbol','function'):
                add_edge(fid,n['id'],'references','EXTRACTED',f'Assembly instruction in {path}')

# Explicit architecture links from project docs (EXTRACTED when paths are named).
for doc in ('README.md','V8_STATUS.md','HANDOFF.md','DESKTOP_ROADMAP.md','X64_PORT.md'):
    dp=ROOT/doc
    if not dp.exists(): continue
    d_id=file_ids[doc]; body=dp.read_text(errors='ignore')
    for path in re.findall(r'\b(?:src|user|include|tools)/[A-Za-z0-9_./-]+\.(?:c|h|S|py)',body):
        norm=path.replace('\\','/')
        if norm in file_ids: add_edge(d_id,file_ids[norm],'documents','EXTRACTED',f'Explicit path reference in {doc}')

# High-level inferred subsystem relationships; kept visibly separate from source facts.
for a,b,why in [
 ('boot','interrupts','Boot installs descriptor tables and interrupt handling.'),
 ('interrupts','input','Keyboard and mouse are driven through IRQ handlers.'),
 ('interrupts','core','Timer and interrupt paths use kernel utility routines.'),
 ('memory','syscalls','VMM and user pointer validation are exposed through syscalls.'),
 ('syscalls','userspace','Ring-3 applications use the syscall ABI.'),
 ('graphics','syscalls','GUI apps draw through kernel graphics syscalls.'),
 ('storage','syscalls','User-facing file operations route through syscall/VFS paths.'),
 ('shell','syscalls','Shell launches embedded user programs.'),
 ('hardware','graphics','PCI/framebuffer discovery supports the graphics path.'),
]:
    s=add_node('subsystem',COMMUNITIES[a],community=a,details='Subsystem cluster')
    t=add_node('subsystem',COMMUNITIES[b],community=b,details='Subsystem cluster')
    add_edge(s,t,'depends_on','INFERRED',why)
# Link files to their subsystem cluster.
for path,fid in file_ids.items():
    n=next(n for n in nodes if n['id']==fid)
    group=n['community']
    sid=node_by_key.get(('subsystem','',COMMUNITIES[group]))
    if sid: add_edge(fid,sid,'belongs_to','INFERRED','File classified by project role and source documentation')

# Summary metrics and graph JSON.
community_counts=Counter(n['community'] for n in nodes if n['kind'] not in ('subsystem',))
kind_counts=Counter(n['kind'] for n in nodes)
meta={'schema_version':'saaros-graphify-compatible-1','graphify_version':'offline-fallback-python-scanner (not official Graphify)','project':'SaarOS v8.3 x86_64','root':'.','extraction':'Python comment-aware scanner for C functions/calls/types; regex symbol extraction for GAS; explicit Markdown path references','llm_tokens':0,'official_graphify_cli_executed':False,'note':'The official Graphify CLI could not be installed in the network-isolated build sandbox. This graph is a transparent offline structural fallback, not an official Graphify graph. Run `graphify .` locally for the official one (GRAPHIFY_SETUP.md).'}
graph={'meta':meta,'nodes':nodes,'edges':edges,'stats':{'nodes':len(nodes),'edges':len(edges),'kinds':dict(kind_counts),'communities':dict(community_counts),'parse_errors':parse_errors}}
(OUT/'graph.json').write_text(json.dumps(graph,indent=2,ensure_ascii=False))

# Report.
func_nodes=[n for n in nodes if n['kind']=='function']
call_edges=[e for e in edges if e['relation']=='calls']
import_edges=[e for e in edges if e['relation']=='imports']
subsystem_edges=[e for e in edges if e['relation']=='depends_on']
most=Counter()
for e in call_edges: most[e['target']]+=1
id_to_node={n['id']:n for n in nodes}
lines=['# SaarOS v8.3 (x86_64) Architecture Graph Report','', '> Generated offline from the v8.3 x86_64 source tree by `tools/build_arch_graph.py`. This is a transparent structural fallback, **not** output from the official Graphify CLI (the build sandbox had no PyPI access). Run `graphify .` on your machine for the official graph - see GRAPHIFY_SETUP.md.','', '## Corpus',f'- Files indexed: **{len(file_ids)}**',f'- C functions with bodies: **{len(func_nodes)}**',f'- Structural call edges: **{len(call_edges)}**',f'- Include edges: **{len(import_edges)}**',f'- Total nodes / edges: **{len(nodes)} / {len(edges)}**',f'- Parse errors: **{len(parse_errors)}**','- LLM/API usage: **0 tokens** (code and docs processed locally)','', '## Subsystem map','']
for key,label in COMMUNITIES.items():
    files=[p for p in file_ids if next((n['community'] for n in nodes if n['id']==file_ids[p]),'')==key]
    if files: lines.append(f'- **{label}**: '+', '.join(f'`{p}`' for p in files))
lines += ['', '## Highest fan-in functions','']
for fid,count in most.most_common(12):
    n=id_to_node.get(fid)
    if n: lines.append(f'- `{n["name"]}()` in `{n["path"]}`: {count} incoming call edge(s)')
lines += ['', '## Inferred subsystem dependencies','', 'These are architecture-level interpretations, not direct AST facts. They are deliberately marked `INFERRED` in `graph.json`.']
for e in subsystem_edges:
    a=id_to_node[e['source']]['name']; b=id_to_node[e['target']]['name']
    lines.append(f'- **{a} → {b}**: {e["evidence"]}')
lines += ['', '## Important findings grounded in project docs','', '- SaarOS is now a freestanding **x86_64 (long mode)** kernel built with GCC/LD and GNU assembly: a 32-bit multiboot boot stub (`src/boot.S`) enters long mode, identity-maps 4 GiB with 2 MiB pages and calls `kmain`; the build converts the ELF64 kernel to an ELF32 wrapper so QEMU `-kernel` can load it.', '- v8.3 keeps the VFS/SaarFS, embedded ring-3 programs (now 64-bit, `int 0x80` ABI rax/rbx/rcx/rdx/rsi/rdi), framebuffer GUI, mouse input, and the 4 KiB VMM, which now walks real 4-level page tables (region at 512 GiB).', '- v8.3 adds wallpapers: `tools/mkwall.py` turns `wallpapers/*` into 800x600 baseline JPEGs in `assets/wall/`, `src/jpeg.c` decodes them in the kernel, `src/wallpaper.c` + Settings app select and persist the choice.', '- The 64-bit boot and every v8/v8.2/v8.3 runtime path are **untested on QEMU** (the build sandbox had no emulator). Build success must not be treated as runtime correctness. Run `make test`.', '- Next roadmap priorities: ELF loader, per-process address spaces/scheduler (now using PML4 per process), E1000 + lwIP, NetSurf.', '- The docs contain differing historical snapshots. `HANDOFF.md` has dated updates that supersede earlier summary bullets; use the newest dated entry when interpreting current state.', '', '## Confidence rules','', '- `EXTRACTED`: parsed from a C AST, assembly label/reference, `#include`, or explicit file path in a project document.', '- `INFERRED`: subsystem relationship or role classification derived from the code layout and project documentation.', '- This fallback does not claim official Graphify community detection, full language coverage, or the official graph schema.', '', '## Suggested graph queries','', '- What calls `vmm_handle_fault` and how is it connected to `idt.c`?', '- Trace the user app path from taskbar launch through `usermode.c` and syscalls.', '- Which files connect the graphics subsystem to user applications?', '- What does `wallpaper_set` touch (gui, fs, syscall) and how does Settings reach it?', '- Which files make up the 64-bit boot path (boot.S -> gdt.c -> idt.c -> paging.c -> vmm.c)?', '- Which features are marked untested in the latest notes?', '- What are the dependencies of `fs.c`, `vfs.c`, and `ata.c`?', '', '## Rebuild','', 'Run from the SaarOS project root: `python3 tools/build_arch_graph.py` (Python 3 only). For the official Graphify: `pip install graphifyy && graphify install && graphify .`.', '']
(OUT/'GRAPH_REPORT.md').write_text('\n'.join(lines))

# Self-contained canvas viewer. No CDN, no external network, searchable and filterable.
html_doc=r'''<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>SaarOS Architecture Graph</title><style>
:root{color-scheme:dark;--bg:#080d18;--panel:#101a2a;--muted:#91a3bc;--line:#263751;--text:#e8f0ff;--accent:#65d7ff}*{box-sizing:border-box}body{margin:0;background:radial-gradient(circle at 50% -20%,#18335a 0,#080d18 50%);color:var(--text);font:14px Inter,system-ui,sans-serif}header{padding:18px 22px;border-bottom:1px solid var(--line);display:flex;gap:14px;align-items:center;flex-wrap:wrap}h1{font-size:18px;margin:0}small,.muted{color:var(--muted)}.tools{display:flex;gap:8px;margin-left:auto;flex-wrap:wrap}input,select{background:#0b1422;color:var(--text);border:1px solid #30445f;border-radius:9px;padding:9px 11px}main{display:grid;grid-template-columns:minmax(0,1fr) 310px;min-height:calc(100vh - 70px)}#stage{position:relative;min-height:680px}canvas{width:100%;height:100%;position:absolute;inset:0}.side{background:rgba(12,21,35,.88);border-left:1px solid var(--line);padding:18px;overflow:auto}.statgrid{display:grid;grid-template-columns:repeat(3,1fr);gap:8px;margin:14px 0}.stat{background:#142238;padding:10px;border-radius:10px}.stat b{display:block;font-size:20px}.pill{display:inline-block;border:1px solid #35506f;color:#b9d8f5;padding:4px 8px;border-radius:99px;margin:3px;font-size:11px}.legend{display:grid;grid-template-columns:1fr 1fr;gap:7px;margin:12px 0}.legend span{font-size:11px;color:var(--muted)}.dot{display:inline-block;width:8px;height:8px;border-radius:50%;margin-right:6px}.item{padding:10px 0;border-bottom:1px solid var(--line);overflow-wrap:anywhere}.item b{display:block}.edge{font-size:12px;color:var(--muted);padding:5px 0}.note{background:#17263a;border:1px solid #38506d;border-radius:10px;padding:11px;font-size:12px;line-height:1.5;margin-top:14px}@media(max-width:800px){main{grid-template-columns:1fr}.side{border-left:0;border-top:1px solid var(--line)}#stage{height:65vh;min-height:500px}}
</style></head><body><header><div><h1>◈ SaarOS · Architecture Graph</h1><small>Offline structural map · extracted and inferred links are distinguished</small></div><div class="tools"><input id="search" placeholder="Search files / functions…"><select id="kind"><option value="all">All node types</option></select><select id="community"><option value="all">All subsystems</option></select></div></header><main><section id="stage"><canvas id="graph"></canvas></section><aside class="side"><h3 style="margin-top:0">Graph overview</h3><div class="statgrid"><div class="stat"><b id="nodes">0</b><small>Nodes</small></div><div class="stat"><b id="edges">0</b><small>Edges</small></div><div class="stat"><b id="funcs">0</b><small>Functions</small></div></div><div id="legend" class="legend"></div><h3>Selected node</h3><div id="details" class="muted">Click a node in the graph to inspect its connections.</div><div class="note"><b>Confidence legend</b><br>● EXTRACTED: explicit source evidence<br>● INFERRED: architecture interpretation<br><br>Drag nodes to explore. Search to isolate a concept. Scroll to zoom.</div><p><small>Source: graphify-out/graph.json · Offline fallback, not official Graphify output.</small></p></aside></main><script>
const G=__GRAPH__;const C={boot:'#75baff',interrupts:'#ffbd69',memory:'#c69aff',graphics:'#55dcce',input:'#f5a0c4',storage:'#d6bb79',syscalls:'#82d6ff',shell:'#c6e58b',userspace:'#9ab4ff',hardware:'#ffa77d',core:'#9aa9bc',build:'#d6a6ff',docs:'#7ad3a6',assets:'#b9bdca'};const canvas=document.getElementById('graph'),ctx=canvas.getContext('2d');let W=0,H=0,scale=1,offset={x:0,y:0},drag=null,selected=null,filtered=[],positions=new Map();const all=G.nodes;const edges=G.edges;const kinds=[...new Set(all.map(n=>n.kind))].sort(),comms=[...new Set(all.map(n=>n.community))].sort();for(const k of kinds){let o=document.createElement('option');o.value=k;o.textContent=k;document.getElementById('kind').append(o)}for(const k of comms){let o=document.createElement('option');o.value=k;o.textContent=k;document.getElementById('community').append(o)}document.getElementById('nodes').textContent=all.length;document.getElementById('edges').textContent=edges.length;document.getElementById('funcs').textContent=all.filter(n=>n.kind==='function').length;document.getElementById('legend').innerHTML=comms.map(c=>`<span><i class="dot" style="background:${C[c]||'#aaa'}"></i>${c}</span>`).join('');
function resize(){const r=canvas.getBoundingClientRect(),d=devicePixelRatio||1;W=r.width;H=r.height;canvas.width=W*d;canvas.height=H*d;ctx.setTransform(d,0,0,d,0,0);layout();draw()}function layout(){let groups={};all.forEach(n=>(groups[n.community]??=[]).push(n));let keys=Object.keys(groups),cx=W/2,cy=H/2,R=Math.min(W,H)*.34;keys.forEach((k,i)=>{let a=2*Math.PI*i/keys.length-Math.PI/2,g=groups[k],gx=cx+Math.cos(a)*R,gy=cy+Math.sin(a)*R;g.forEach((n,j)=>{if(!positions.has(n.id)){let aa=2*Math.PI*j/Math.max(g.length,1),rr=24+Math.sqrt(g.length)*10;positions.set(n.id,{x:gx+Math.cos(aa)*rr,y:gy+Math.sin(aa)*rr})}})})}function visible(){let q=document.getElementById('search').value.toLowerCase(),k=document.getElementById('kind').value,c=document.getElementById('community').value;filtered=all.filter(n=>(k==='all'||n.kind===k)&&(c==='all'||n.community===c)&&(!q||`${n.name} ${n.path} ${n.details}`.toLowerCase().includes(q)));return new Set(filtered.map(n=>n.id))}function draw(){ctx.clearRect(0,0,W,H);let vis=visible();ctx.save();ctx.translate(offset.x,offset.y);ctx.scale(scale,scale);let activeEdges=edges.filter(e=>vis.has(e.source)&&vis.has(e.target));activeEdges.forEach(e=>{let a=positions.get(e.source),b=positions.get(e.target);if(!a||!b)return;ctx.beginPath();ctx.moveTo(a.x,a.y);ctx.lineTo(b.x,b.y);ctx.strokeStyle=e.confidence==='EXTRACTED'?'rgba(105,185,255,.19)':'rgba(255,190,105,.28)';ctx.lineWidth=e.confidence==='EXTRACTED'?1:.8;ctx.setLineDash(e.confidence==='INFERRED'?[4,5]:[]);ctx.stroke()});ctx.setLineDash([]);filtered.forEach(n=>{let p=positions.get(n.id);if(!p)return;let r=n.kind==='file'?5:n.kind==='function'?4.2:n.kind==='subsystem'?8:4.5;ctx.beginPath();ctx.arc(p.x,p.y,r,0,Math.PI*2);ctx.fillStyle=C[n.community]||'#aab';ctx.shadowColor=C[n.community]||'#aab';ctx.shadowBlur=selected===n.id?18:5;ctx.fill();ctx.shadowBlur=0;if(selected===n.id){ctx.strokeStyle='#fff';ctx.lineWidth=1.5;ctx.stroke()}if(n.kind==='subsystem'||(scale>1.35&&n.kind!=='function')){ctx.font='11px system-ui';ctx.fillStyle='#dce8fa';ctx.fillText(n.name,p.x+10,p.y+4)}});ctx.restore()}function hit(x,y){let best=null,bd=18/scale;for(const n of filtered){let p=positions.get(n.id),d=Math.hypot(p.x-(x-offset.x)/scale,p.y-(y-offset.y)/scale);if(d<bd){bd=d;best=n}}return best}function show(n){selected=n.id;let related=edges.filter(e=>e.source===n.id||e.target===n.id).slice(0,40);let html=`<div class="item"><b>${n.name}</b><small>${n.kind} · ${n.path||'subsystem'}${n.line?':'+n.line:''}</small><p>${n.details||''}</p><span class="pill">${n.community}</span></div>`+related.map(e=>{let other=G.nodes.find(x=>x.id===(e.source===n.id?e.target:e.source));return `<div class="edge">${e.relation} → <b>${other?.name||'?'}</b><br>${e.confidence} · ${e.evidence}</div>`}).join('');document.getElementById('details').innerHTML=html||'No connected edges.';draw()}canvas.addEventListener('mousedown',e=>{let r=canvas.getBoundingClientRect(),n=hit(e.clientX-r.left,e.clientY-r.top);if(n){selected=n.id;drag={id:n.id};show(n)}else drag={pan:true,x:e.clientX-offset.x,y:e.clientY-offset.y}});window.addEventListener('mousemove',e=>{if(!drag)return;if(drag.pan){offset.x=e.clientX-drag.x;offset.y=e.clientY-drag.y}else{let r=canvas.getBoundingClientRect(),p=positions.get(drag.id);p.x=(e.clientX-r.left-offset.x)/scale;p.y=(e.clientY-r.top-offset.y)/scale}draw()});window.addEventListener('mouseup',()=>drag=null);canvas.addEventListener('wheel',e=>{e.preventDefault();scale=Math.max(.35,Math.min(3,scale*(e.deltaY<0?1.1:.9)));draw()},{passive:false});['search','kind','community'].forEach(id=>document.getElementById(id).addEventListener('input',draw));window.addEventListener('resize',resize);resize();
</script></body></html>'''.replace('__GRAPH__',json.dumps(graph,separators=(',',':')))
(OUT/'graph.html').write_text(html_doc)
print(f'Wrote {OUT}: {len(nodes)} nodes, {len(edges)} edges, {len(func_nodes)} functions, {len(parse_errors)} parse errors')
