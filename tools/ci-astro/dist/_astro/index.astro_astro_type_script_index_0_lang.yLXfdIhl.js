import{a as e,b as t,c as n,d as r,f as i,g as a,h as o,l as s,m as c,n as ee,o as l,p as u,r as te,s as d,t as f,u as ne,v as p}from"./icons.DwbTCHah.js";import{i as re,n as ie,r as ae}from"./auth.CiUOGTJU.js";function oe(){let e=new URLSearchParams(window.location.search),t=(e.get(`status`)||`all`).toLowerCase(),n=[`all`,`success`,`failure`,`running`,`queued`,`cancelled`].includes(t)?t:`all`;return{repo:e.get(`repo`)||``,target:e.get(`target`)||``,status:n,sha:e.get(`sha`)||``,branch:e.get(`branch`)||``,q:e.get(`q`)||``,sort:e.get(`sort`)===`duration`?`duration`:``,view:e.get(`view`)===`grouped`?`grouped`:`list`,live:e.get(`live`)!==`0`}}function m(e){let t={...h,...e},n=new URLSearchParams;t.repo&&n.set(`repo`,t.repo),t.target&&n.set(`target`,t.target),t.status&&t.status!==`all`&&n.set(`status`,t.status),t.sha&&n.set(`sha`,t.sha),t.branch&&n.set(`branch`,t.branch),t.q.trim()&&n.set(`q`,t.q.trim()),t.sort===`duration`&&n.set(`sort`,`duration`),t.view===`grouped`&&n.set(`view`,`grouped`),t.live||n.set(`live`,`0`);let r=n.toString();return r?`/?${r}`:`/`}var h=oe(),g=[],_={},v=[],y=null,b=null,x=``,S=h.live?`poll`:`paused`,C=null,w=null,T=null,E=2e3,D=null,O=null,se=2e3,ce=null,k=5;function le(){let e=ae(),t=window.prompt(`Enter holyWisp CI Bearer token (leave empty to clear):`,e);t!==null&&(re(t),Z(!0),aa(),$(),h.live&&X())}function ue(e){let n=!!ae();P.innerHTML=`<div class="Box">
        <div class="Box-header d-flex flex-items-center flex-justify-between flex-wrap gap-2">
          <div class="f5 text-bold color-fg-danger">Unauthorized</div>
          <span class="ci-status-pill ci-status-pill--danger">Auth required</span>
        </div>
        <div class="Box-row p-4">
          <p class="f5 mb-2">${t(e)}</p>
          <p class="f6 color-fg-muted mb-3">Set a Bearer token in local browser storage to access protected endpoints, or retry once access is restored.</p>
          <div class="d-flex flex-wrap gap-2">
            <button type="button" id="btn-set-ci-token" class="btn btn-sm">${n?`Update API token`:`Set API token`}</button>
            <button type="button" id="btn-retry-runs" class="btn btn-sm">Retry</button>
          </div>
        </div>
      </div>`,document.getElementById(`btn-set-ci-token`)?.addEventListener(`click`,le),document.getElementById(`btn-retry-runs`)?.addEventListener(`click`,()=>{Z(!0),h.live&&X()})}var de=document.getElementById(`sidebar-toggle`),et=document.getElementById(`sidebar-toggle-hint`),tt=document.getElementById(`sidebar-nav`),A=document.getElementById(`repo-list`),nt=document.getElementById(`repos-count`),rt=document.getElementById(`all-runs-count`),it=document.getElementById(`filter-all-repos`),j=document.getElementById(`targets-list`),at=document.getElementById(`targets-count`),M=document.getElementById(`target-select`),ot=document.getElementById(`runs-heading`),st=document.getElementById(`active-filter-chips`),N=document.getElementById(`context-panel-root`),P=document.getElementById(`runs-root`),ct=document.getElementById(`last-updated`),lt=document.getElementById(`runs-search`),ut=document.getElementById(`runs-search-count`),dt=document.getElementById(`btn-refresh`),en=document.getElementById(`btn-live-toggle`),F=document.getElementById(`live-toggle-dot`),I=document.getElementById(`live-toggle-label`),tn=document.querySelectorAll(`[data-state-filter]`),nn=document.querySelectorAll(`[data-view-mode]`),rn=document.getElementById(`stat-total`),an=document.getElementById(`stat-passed`),on=document.getElementById(`stat-failed`),sn=document.getElementById(`stat-active`),cn=document.getElementById(`stat-queued`),ln=document.getElementById(`stat-median`),un=document.getElementById(`stat-median-link`),dn=document.getElementById(`stat-busiest`),L=document.getElementById(`stat-busiest-link`),R=!1,z=null,er=null;function B(e){de.setAttribute(`aria-expanded`,e?`true`:`false`),et.textContent=e?`Hide`:`Show`,tt.hidden=window.innerWidth<=900&&!e}de.addEventListener(`click`,()=>{B(de.getAttribute(`aria-expanded`)!==`true`)});var tr=window.matchMedia?window.matchMedia(`(max-width: 900px)`):null;function nr(){window.innerWidth<=900?B(!1):B(!0)}nr(),tr&&typeof tr.addEventListener==`function`&&tr.addEventListener(`change`,nr),window.addEventListener(`resize`,()=>{window.innerWidth>900&&tt.hidden&&B(!0)});function V(e,t=!1){R=!1;let n={...h,...e},r=m(n);h=n,t?window.history.replaceState(h,``,r):window.history.pushState(h,``,r),rr(),K()}function rr(){lt.value=h.q,tn.forEach(e=>{let t=e.dataset.stateFilter||`all`,n=t===h.status;e.classList.toggle(`selected`,n),n?e.setAttribute(`aria-current`,`page`):e.removeAttribute(`aria-current`),e.href=m({status:t})}),nn.forEach(e=>{let t=e.dataset.viewMode===`grouped`?`grouped`:`list`,n=t===h.view;e.classList.toggle(`selected`,n),n?e.setAttribute(`aria-current`,`page`):e.removeAttribute(`aria-current`),e.href=m({view:t})}),J()}function ir(e){let t=new Set;for(let n of e.targets)n.name&&t.add(n.name);for(let n of e.steps)for(let e of n.targets)e.name&&t.add(e.name);return Array.from(t)}function ar(e,t){if(!t)return!0;let n=t.toLowerCase();return!!(ir(e).some(e=>e.toLowerCase()===n)||e.stepsSummary&&e.stepsSummary.toLowerCase().includes(n))}function or(e){if(!u(e.effectiveState))return null;let t=e.steps.find(e=>e.status===`running`||e.status===`in_progress`);if(t)return{name:t.name,status:t.status};let n=e.steps.find(e=>e.status===`queued`||e.status===`pending`);return n?{name:n.name,status:n.status}:null}function sr(e){let t=h.q.trim().toLowerCase(),n=e.filter(e=>{if(h.repo&&e.repo!==h.repo&&e.slug!==h.repo||h.target&&!ar(e,h.target))return!1;if(h.sha){let t=h.sha.toLowerCase();if(!e.sha||!e.sha.toLowerCase().startsWith(t))return!1}if(h.branch&&e.branch!==h.branch)return!1;let n=d(e.effectiveState);if(h.status===`success`&&n!==`success`||h.status===`failure`&&n!==`failure`||h.status===`running`&&n!==`running`||h.status===`queued`&&n!==`queued`||h.status===`cancelled`&&n!==`cancelled`)return!1;if(t){let r=ir(e).join(` `);if(!`${e.id} ${e.repo} ${e.slug} ${e.branch} ${e.sha} ${e.runner} ${e.effectiveState} ${n} ${e.event} ${e.stepsSummary} ${r}`.toLowerCase().includes(t))return!1}return!0});return h.sort===`duration`?[...n].sort((e,t)=>(t.durationMs??-1)-(e.durationMs??-1)):n}function cr(e){if(!e)return``;let t=g.find(t=>t.fullName===e||t.slug===e);return t?t.fullName:e}function H(){let e=y??n(v);rn.textContent=String(e.totalRuns),an.textContent=String(e.passed),on.textContent=String(e.failed),sn.textContent=String(e.active),cn.textContent=String(e.queued),ln.textContent=r(e.medianDurationMs)||`-`,h.sort===`duration`?un.setAttribute(`aria-current`,`page`):un.removeAttribute(`aria-current`),un.href=m({sort:h.sort===`duration`?``:`duration`});let t=cr(e.busiestRepo);t?(dn.textContent=`${t} (${e.busiestRepoCount})`,L.href=`/?repo=${encodeURIComponent(t)}`,L.dataset.navRepo=t):(dn.textContent=`-`,L.href=`/`,delete L.dataset.navRepo)}function U(){let e=new Map;for(let t of v)e.set(t.repo,(e.get(t.repo)||0)+1);if(rt.textContent=String(y?.totalRuns??v.length),nt.textContent=String(g.length),!h.repo&&!h.target&&!h.sha&&!h.branch&&!h.sort&&h.status===`all`?it.setAttribute(`aria-current`,`page`):it.removeAttribute(`aria-current`),g.length===0){if(Q){nt.textContent=`-`,A.innerHTML=ca(`li`);return}A.innerHTML=`<li class="f6 color-fg-muted px-2 py-1">No repositories configured.</li>`}else A.innerHTML=g.map(n=>{let r=h.repo===n.fullName||h.repo===n.slug,i=typeof y?.byRepo?.[n.slug]==`number`?y.byRepo[n.slug]:typeof n.runCount==`number`?n.runCount:e.get(n.fullName)??0,a=m({repo:n.fullName,sha:``,branch:``}),o=t(`${n.fullName} (${n.defaultBranch}) - steps: ${n.steps}`);return`<li>
            <a href="${t(a)}" class="ci-nav-item" data-nav-repo="${t(n.fullName)}" ${r?`aria-current="page"`:``} title="${o}">
              ${f(`repo`,15,n.exists?`color-fg-muted`:`color-fg-danger`)}
              <span class="ci-nav-label">${t(n.fullName)}</span>
              <span class="Counter ci-tabular">${i}</span>
            </a>
          </li>`}).join(``)}function lr(e,t){let n=[];return t.native&&n.push(`native`),t.sandbox&&n.push(`bwrap`),t.mingw&&n.push(`mingw`),t.wine&&n.push(`wine`),t.gcc&&n.push(`gcc`),t.osxcross&&n.push(`osxcross`),t.zig&&n.push(`zig`),t.qemu&&n.push(`qemu`),t.dmgStaged&&n.push(`dmg`),t.xnuMetalAvailable&&n.push(`xnu`),n.length?n.join(`+`):e}function ur(){let e=new Map,t=new Set(Object.keys(_||{}));if(y?.byTarget)for(let e of Object.keys(y.byTarget))t.add(e);for(let e of v)for(let n of ir(e))t.add(n);for(let n of t)if(y?.byTarget&&typeof y.byTarget[n]==`number`)e.set(n,y.byTarget[n]);else{let t=0;for(let e of v)ar(e,n)&&t++;e.set(n,t)}return e}function W(){let e=Object.entries(_||{}),n=e.filter(([,e])=>e.available).length;at.textContent=e.length?`${n}/${e.length}`:`0`;let r=ur(),i=Array.from(r.entries()).filter(([,e])=>e>0).map(([e])=>e);if(i.length>0?(M.disabled=!1,M.innerHTML=`<option value="">All targets</option>`+i.map(e=>{let n=r.get(e)||0;return`<option value="${t(e)}" ${h.target===e?`selected`:``}>${t(e)} (${n})</option>`}).join(``)):(M.disabled=!0,M.innerHTML=`<option value="">All targets (0 tagged)</option>`),e.length===0){if(oa){at.textContent=`-`,j.innerHTML=ca(`div`);return}j.innerHTML=`<div class="f6 color-fg-muted px-2 py-1">No targets reported.</div>`}else j.innerHTML=e.map(([e,n])=>{let i=n.available?`ci-engine-dot--ok`:`ci-engine-dot--err`,a=lr(e,n),o=r.get(e)??n.runCount??0,s=h.target===e;if(o===0&&!s)return`<span class="ci-target-row" aria-disabled="true" title="${t(`${e} (${a}) - 0 runs`)}">
              <span class="ci-target-name">
                <span class="ci-engine-dot ${i}"></span>
                <span>${t(e)}</span>
              </span>
              <span class="d-inline-flex flex-items-center gap-1">
                <span class="ci-target-detail">${t(a)}</span>
                <span class="Counter ci-tabular">0</span>
              </span>
            </span>`;let c=m({target:s?``:e});return`<a href="${t(c)}" class="ci-target-row" data-nav-target="${t(s?``:e)}" ${s?`aria-current="page"`:``} title="${t(`Filter runs by ${e} (${o} runs, ${a})`)}">
            <span class="ci-target-name">
              <span class="ci-engine-dot ${i}"></span>
              <span>${t(e)}</span>
            </span>
            <span class="d-inline-flex flex-items-center gap-1">
              <span class="ci-target-detail">${t(a)}</span>
              <span class="Counter ci-tabular">${o}</span>
            </span>
          </a>`}).join(``)}function dr(){let e=[];h.repo&&e.push(`<a href="${t(m({repo:``}))}" class="Label Label--accent ci-badge-link" data-clear-key="repo" title="Clear repository filter">repo: ${t(h.repo)} ${f(`x`,11,`ml-1`)}</a>`),h.target&&e.push(`<a href="${t(m({target:``}))}" class="Label Label--accent ci-badge-link" data-clear-key="target" title="Clear target filter">target: ${t(h.target)} ${f(`x`,11,`ml-1`)}</a>`),h.sha&&e.push(`<a href="${t(m({sha:``}))}" class="Label Label--accent ci-badge-link ci-mono" data-clear-key="sha" title="Clear commit filter">commit: ${t(p(h.sha))} ${f(`x`,11,`ml-1`)}</a>`),h.branch&&e.push(`<a href="${t(m({branch:``}))}" class="Label Label--accent ci-badge-link" data-clear-key="branch" title="Clear branch filter">branch: ${t(h.branch)} ${f(`x`,11,`ml-1`)}</a>`),h.status!==`all`&&e.push(`<a href="${t(m({status:`all`}))}" class="Label Label--secondary ci-badge-link" data-clear-key="status" title="Clear status filter">status: ${t(h.status)} ${f(`x`,11,`ml-1`)}</a>`),h.sort===`duration`&&e.push(`<a href="${t(m({sort:``}))}" class="Label Label--secondary ci-badge-link" data-clear-key="sort" title="Clear sort">sort: duration ${f(`x`,11,`ml-1`)}</a>`),st.innerHTML=e.join(``)}function ei(n){if(h.sha){let e=v.filter(e=>e.sha&&e.sha.toLowerCase().startsWith(h.sha.toLowerCase())),n=e[0]?.sha||h.sha,r=Array.from(new Set(e.map(e=>e.repo))),i=Array.from(new Set(e.map(e=>e.branch).filter(Boolean))),a=e.filter(e=>e.effectiveState===`success`).length,o=e.filter(e=>e.effectiveState===`failure`||e.effectiveState===`error`).length,s=e.filter(e=>u(e.effectiveState)).length;N.style.display=`block`,N.innerHTML=`<section class="ci-context-panel" aria-label="Commit runs overview">
          <div class="ci-context-header">
            <div class="d-flex flex-items-center flex-wrap gap-2">
              ${f(`git-commit`,16,`color-fg-muted`)}
              <span class="f5 text-bold">Commit</span>
              <code class="ci-mono f5">${t(n)}</code>
              <button type="button" id="btn-copy-commit-sha" class="btn btn-sm">Copy SHA</button>
            </div>
            <a href="/" class="btn btn-sm" data-nav-reset="true">All workflow runs</a>
          </div>
          <div class="ci-context-body d-flex flex-wrap flex-items-center gap-3 f6 color-fg-muted">
            <span><strong>${e.length}</strong> run${e.length===1?``:`s`} across <strong>${r.length}</strong> repositor${r.length===1?`y`:`ies`}</span>
            ${i.length?`<span>Branches: <span class="ci-mono">${t(i.join(`, `))}</span></span>`:``}
            <span class="color-fg-success">${a} passed</span>
            <span class="color-fg-danger">${o} failed</span>
            ${s>0?`<span class="color-fg-attention">${s} active</span>`:``}
          </div>
        </section>`,document.getElementById(`btn-copy-commit-sha`)?.addEventListener(`click`,async e=>{let t=e.currentTarget;try{await navigator.clipboard.writeText(n),t.textContent=`Copied`,window.setTimeout(()=>{t.textContent=`Copy SHA`},1500)}catch{}})}else if(h.repo){let n=g.find(e=>e.fullName===h.repo||e.slug===h.repo),a=v.filter(e=>e.repo===h.repo||e.slug===h.repo),o=a[0]||null,s=a.slice(0,10),c=new Set;for(let e of s)for(let t of e.targets)c.add(t.name);let l=Array.from(c),u=``;if(l.length>0){let n=l.map(n=>{let i=s.map(i=>{let a=i.targets.find(e=>e.name===n);return a?`<a href="/runs/${encodeURIComponent(i.id)}" class="ci-matrix-dot-link" title="${t(`${n} on #${i.id} (${p(i.sha)}): ${a.status} (${r(a.durationMs)})`)}">${e(a.status,14)}</a>`:`<span class="color-fg-muted" title="Not run">-</span>`}).join(``),a=s.map(e=>e.targets.find(e=>e.name===n)).find(Boolean),o=a?a.status:`unknown`;return`<tr>
                <td class="ci-mono text-bold"><a href="${t(m({target:n}))}" class="ci-meta-link" data-nav-target="${t(n)}">${t(n)}</a></td>
                <td><span class="${ee(o)}">${t(o)}</span></td>
                <td><div class="ci-matrix-dots">${i}</div></td>
              </tr>`}).join(``);u=`<div class="ci-repo-matrix-wrap">
            <table class="ci-repo-matrix">
              <thead>
                <tr>
                  <th>Target</th>
                  <th>Latest</th>
                  <th>Last ${s.length} runs (newest left)</th>
                </tr>
              </thead>
              <tbody>${n}</tbody>
            </table>
          </div>`}else u=`<div class="f6 color-fg-muted mt-2">No per-target matrix history recorded for recent runs of this repository.</div>`;let te=o?`<div class="d-flex flex-wrap flex-items-center gap-2 f6 mt-2">
              <span class="color-fg-muted">Latest run:</span>
              ${e(o.effectiveState,14)}
              <a href="/runs/${encodeURIComponent(o.id)}" class="ci-mono text-bold">#${t(o.id)}</a>
              <span class="${ee(o.effectiveState)}">${t(o.effectiveState)}</span>
              <span class="color-fg-muted">${t(r(o.durationMs))}</span>
              <span class="color-fg-muted">${t(i(o.startedAt))}</span>
            </div>`:`<div class="f6 color-fg-muted mt-2">No runs recorded yet for this repository.</div>`;N.style.display=`block`,N.innerHTML=`<section class="ci-context-panel" aria-label="Repository overview">
          <div class="ci-context-header">
            <div class="d-flex flex-items-center flex-wrap gap-2">
              ${f(`repo`,16,`color-fg-muted`)}
              <span class="f4 text-bold">${t(n?.fullName||h.repo)}</span>
              ${n?.defaultBranch?`<span class="branch-name f6">${t(n.defaultBranch)}</span>`:``}
              ${n?.steps?`<span class="f6 color-fg-muted ci-mono">${t(n.steps)}</span>`:``}
            </div>
            <a href="/" class="btn btn-sm" data-nav-reset="true">All workflow runs</a>
          </div>
          <div class="ci-context-body">
            ${te}
            ${u}
          </div>
        </section>`}else if(h.target){let e=_[h.target],r=n.filter(e=>e.effectiveState===`success`||e.effectiveState===`passed`).length,i=n.filter(e=>e.effectiveState===`failure`||e.effectiveState===`failed`||e.effectiveState===`error`||e.effectiveState===`timed_out`).length,a=v.filter(e=>u(e.effectiveState)&&!e.hasTargets).length,o=e?lr(h.target,e):`build target`;N.style.display=`block`,N.innerHTML=`<section class="ci-context-panel" aria-label="Target overview">
          <div class="ci-context-header">
            <div class="d-flex flex-items-center flex-wrap gap-2">
              ${f(`cpu`,16,`color-fg-muted`)}
              <span class="f4 text-bold ci-mono">${t(h.target)}</span>
              <span class="Label ${e?.available?`Label--success`:`Label--secondary`}">${e?.available?`available`:`reported`}</span>
              <span class="f6 color-fg-muted ci-mono">${t(o)}</span>
            </div>
            <a href="/" class="btn btn-sm" data-nav-reset="true">All workflow runs</a>
          </div>
          <div class="ci-context-body d-flex flex-wrap gap-3 f6 color-fg-muted">
            <span><strong>${n.length}</strong> matching run${n.length===1?``:`s`}</span>
            <span class="color-fg-success">${r} passed</span>
            <span class="color-fg-danger">${i} failed</span>
            ${a>0?`<span>${a} in-progress/queued run${a===1?``:`s`} have target not assigned yet (<a href="/?status=running" data-nav-status="running">view running</a> / <a href="/?status=queued" data-nav-status="queued">view queued</a>)</span>`:``}
          </div>
        </section>`}else N.style.display=`none`,N.innerHTML=``}function ti(n,a=!1){let o=`/runs/${encodeURIComponent(n.id)}`,s=n.effectiveState,c=d(s),u=or(n),re=u?`<span class="ci-live-step-text">${t(u.name)} (${t(l(u.status).toLowerCase())})</span>`:``,ie=n.targets.length?n.targets.map(e=>`<a href="${t(m({target:e.name}))}" class="${ee(e.status)} f6 ci-mono ci-badge-link" data-nav-target="${t(e.name)}" title="View runs for target ${t(e.name)} (${t(l(e.status))})">${t(e.name)}</a>`).join(``):``,ae=n.runner?`<span class="ci-runner-chip" title="Runner: ${t(n.runner)}">${f(`server`,11)}<span>${t(n.runner)}</span></span>`:``,oe=n.stepsSummary?`<span class="ci-steps-inline" title="Steps: ${t(n.stepsSummary)}">${t(n.stepsSummary.replace(/,/g,` / `))}</span>`:``,h=c===`failure`?`ci-run-error-line--danger`:`ci-run-error-line--muted`,g=n.error?`<div class="ci-run-error-line ${h}" title="${t(n.error)}">${t(n.error)}</div>`:``,_=c===`running`&&n.startedAt&&n.durationMs===null,v=_&&n.startedAt?Math.max(0,Date.now()-n.startedAt):n.durationMs,y=r(v),b=_&&n.startedAt?`data-live-started="${n.startedAt}"`:``,x=i(n.startedAt),S=ne(n.startedAt),C=a?``:`<a href="${t(m({repo:n.repo,sha:``,branch:``}))}" class="ci-run-title" data-nav-repo="${t(n.repo)}" title="${t(n.repo)}">${t(n.repo)}</a>`,w=n.sha?`<a href="${t(m({sha:n.sha,repo:``,branch:``}))}" class="ci-icon-text ci-mono ci-meta-link" data-nav-sha="${t(n.sha)}" title="View all runs for commit ${t(n.sha)}">
            ${f(`git-commit`,12)}
            <span>${t(p(n.sha))}</span>
          </a>`:``,T=n.branch?`<a href="${t(m({branch:n.branch}))}" class="branch-name ci-icon-text ci-badge-link ci-branch-chip" data-nav-branch="${t(n.branch)}" title="Filter by branch ${t(n.branch)}">
            ${f(`git-branch`,12)}
            <span>${t(n.branch)}</span>
          </a>`:``,E=c===`success`||c===`failure`||c===`running`||c===`queued`||c===`cancelled`?c:`all`,D=m({status:E}),O=y?`<span class="ci-icon-text ci-mono" title="Duration">
            ${f(`clock`,12,`color-fg-muted`)}
            <span ${b}>${t(y)}</span>
          </span>`:`<span></span>`;return`<div class="ci-run-status-col">${e(s,16)}</div>
      <div class="ci-run-body">
        <div class="ci-run-line1">
          ${C}
          <a href="${o}" class="${a?`ci-run-title ci-mono`:`ci-run-id-link`}">#${t(n.id)}</a>
          <a href="${t(D)}" class="${te(s)}" data-nav-status="${t(E)}">${t(l(s))}</a>
          ${re}
        </div>
        <div class="ci-run-meta">
          ${T}
          ${w}
          ${ae}
          ${n.event?`<span class="ci-event-meta">${t(n.event)}</span>`:``}
          ${n.sandboxed===!0?`<span class="ci-event-meta" title="Bubblewrap sandboxed">bwrap</span>`:``}
          ${ie}
          ${oe}
        </div>
        ${g}
      </div>
      <div class="ci-run-right">
        ${O}
        <span class="f6 color-fg-muted" title="${t(S)}">${t(x)}</span>
        <a href="${o}" class="ci-run-chevron" aria-label="Open run ${t(n.id)}" title="Open run #${t(n.id)}">${f(`chevron-right`,15)}</a>
      </div>`}function ni(e,n=!1){return e.map(e=>`<div class="Box-row ci-run-row" data-run-row-id="${t(e.id)}" data-run-state="${t(d(e.effectiveState))}" data-hide-repo="${n?`1`:`0`}">${ti(e,n)}</div>`).join(``)}function G(e){let n=0,r=0,i=0,a=0,o=0;for(let t of e){let e=d(t.effectiveState);e===`success`?n++:e===`failure`?r++:e===`running`?i++:e===`queued`?a++:e===`cancelled`&&o++}return`<div class="d-inline-flex flex-items-center flex-wrap gap-1 f6">
        <a href="${t(m({status:`success`}))}" class="ci-count-link ci-count-link--success" data-nav-status="success">${n} passed</a>
        <a href="${t(m({status:`failure`}))}" class="ci-count-link ci-count-link--danger" data-nav-status="failure">${r} failed</a>
        <a href="${t(m({status:`running`}))}" class="ci-count-link ci-count-link--attention" data-nav-status="running">${i} running</a>
        ${a>0?`<a href="${t(m({status:`queued`}))}" class="ci-count-link" data-nav-status="queued">${a} queued</a>`:``}
        ${o>0?`<a href="${t(m({status:`cancelled`}))}" class="ci-count-link" data-nav-status="cancelled">${o} cancelled</a>`:``}
      </div>`}function ri(){ot.textContent=h.sha?`Commit ${p(h.sha)}`:h.repo?h.repo:h.target?`Target ${h.target}`:`All workflow runs`,dr();let n=sr(v);if(ei(n),ut.textContent=h.q.trim()?`${n.length} match${n.length===1?``:`es`}`:``,n.length===0)P.innerHTML=`<div class="Box">
          <div class="Box-header d-flex flex-items-center flex-justify-between flex-wrap gap-2">
            <div id="runs-header-summary" class="f5 text-bold">0 workflow runs</div>
            <div id="runs-header-counts">${G([])}</div>
          </div>
          <div class="blankslate p-5 text-center">
            ${f(`workflow`,24,`color-fg-muted mb-2`)}
            <h3 class="blankslate-heading f4">No workflow runs match this filter</h3>
            <p class="color-fg-muted f5 mt-1">Trigger a build via webhook or <code>holywisp ci trigger</code>, or <a href="/" data-nav-reset="true">reset filters</a>.</p>
          </div>
        </div>`;else if(h.view===`grouped`){let r=new Map;for(let e of n){let t=r.get(e.repo)||[];t.push(e),r.set(e.repo,t)}let i=Array.from(r.entries()).map(([n,r])=>{let i=r[0];return`<details class="Box" open>
              <summary class="Box-header ci-repo-group-summary" style="cursor:pointer;list-style:none">
                <div class="d-flex flex-items-center gap-2">
                  ${e(i.effectiveState,16)}
                  ${f(`repo`,15,`color-fg-muted`)}
                  <a href="${t(m({repo:n}))}" class="f5 text-bold ci-heading-link" data-nav-repo="${t(n)}">${t(n)}</a>
                  <span class="Counter ci-tabular">${r.length}</span>
                </div>
                ${G(r)}
              </summary>
              ${ni(r,!0)}
            </details>`}).join(``);P.innerHTML=`<div class="d-flex flex-items-center flex-justify-between flex-wrap gap-2 mb-2 f6 color-fg-muted">
          <span id="runs-header-summary">${n.length} run${n.length===1?``:`s`} across ${r.size} repositor${r.size===1?`y`:`ies`}</span>
          <div id="runs-header-counts">${G(n)}</div>
        </div>
        <div class="ci-repo-groups">${i}</div>`}else P.innerHTML=`<div class="Box">
        <div class="Box-header d-flex flex-items-center flex-justify-between flex-wrap gap-2">
          <div id="runs-header-summary" class="f5 text-bold ci-tabular">${n.length} workflow run${n.length===1?``:`s`}</div>
          <div id="runs-header-counts">${G(n)}</div>
        </div>
        <div id="runs-rows-container">
          ${ni(n,!1)}
        </div>
      </div>`}function K(){H(),U(),W(),ri()}function ii(e){H(),U(),W();let t=sr(v),n=document.getElementById(`runs-header-summary`),r=document.getElementById(`runs-header-counts`);n&&h.view===`list`&&(n.textContent=`${t.length} workflow run${t.length===1?``:`s`}`),r&&(r.innerHTML=G(t));let i=document.querySelector(`[data-run-row-id="${CSS.escape(e.id)}"]`),a=t.some(t=>t.id===e.id);if(i){if(!a)i.remove();else{let t=i.dataset.hideRepo===`1`;i.dataset.runState=d(e.effectiveState),i.innerHTML=ti(e,t)}return}let o=document.getElementById(`runs-rows-container`);if(a&&o&&h.view===`list`){let t=document.createElement(`div`);t.className=`Box-row ci-run-row`,t.dataset.runRowId=e.id,t.dataset.runState=d(e.effectiveState),t.dataset.hideRepo=`0`,t.innerHTML=ti(e,!1),o.prepend(t)}else ri()}function ai(e){let t=e&&typeof e==`object`&&`run`in e?e.run:e,n=c(t);if(!n.id)return null;let r=t&&typeof t==`object`&&`step`in t?a(t.step):null,i=v.findIndex(e=>e.id===n.id);if(i!==-1){let e=v[i],t=n.steps.length>0?n.steps:[...e.steps];if(r){let e=t.findIndex(e=>e.name===r.name);e===-1?t.push(r):t[e]=r}return v[i]={...e,...n,repo:n.repo&&n.repo!==`unknown`?n.repo:e.repo,slug:n.slug||e.slug,sha:n.sha||e.sha,branch:n.branch||e.branch,runner:n.runner||e.runner,event:n.event||e.event,sandboxed:n.sandboxed===null?e.sandboxed:n.sandboxed,startedAt:n.startedAt??e.startedAt,finishedAt:n.finishedAt??e.finishedAt,heartbeatAt:n.heartbeatAt??e.heartbeatAt,durationMs:n.durationMs??e.durationMs,stepsSummary:n.stepsSummary||(t.length>0?t.map(e=>e.name).join(`,`):e.stepsSummary),steps:t,targets:n.targets.length>0?n.targets:e.targets,hasTargets:n.targets.length>0||e.hasTargets},v[i]}return r&&n.steps.length===0&&(n.steps=[r],n.stepsSummary=r.name),v.unshift(n),n}function oi(e){return e.slice(0,60).map(e=>`${e.id}:${e.effectiveState}:${e.durationMs??``}:${e.steps.map(e=>e.status).join(`,`)}:${e.targets.length}`).join(`|`)}function q(){b?(ct.textContent=`Updated ${i(b)}`,ct.title=ne(b)):(ct.textContent=`Waiting for data...`,ct.title=``)}function J(){en.setAttribute(`aria-pressed`,h.live?`true`:`false`),h.live?S===`ws`?(F.className=`ci-engine-dot ci-engine-dot--ok`,I.textContent=`Live (WS)`):S===`sse`?(F.className=`ci-engine-dot ci-engine-dot--ok`,I.textContent=`Live (SSE)`):S===`unauthorized`?(F.className=`ci-engine-dot ci-engine-dot--err`,I.textContent=`Unauthorized`):S===`disconnected`?(F.className=`ci-engine-dot ci-engine-dot--err`,I.textContent=`Disconnected`):(F.className=`ci-engine-dot ci-engine-dot--busy`,I.textContent=`Live (poll ${k}s)`):(F.className=`ci-engine-dot`,I.textContent=`Paused`)}function Y(){ce!==null&&(window.clearTimeout(ce),ce=null)}function si(){Y(),h.live&&S!==`ws`&&S!==`sse`&&S!==`unauthorized`&&(k=5,J(),ce=window.setTimeout(()=>{Z(!1)},5e3))}function ci(){er===null&&(er=window.setTimeout(()=>{er=null,aa(),$()},300))}function li(e){let t=s(e);if(t.length===0)return;let n=new Map;for(let e of v)n.set(e.id,e);for(let e of t){let t=n.get(e.id);n.set(e.id,t?{...t,...e,steps:e.steps.length>0?e.steps:t.steps,targets:e.targets.length>0?e.targets:t.targets}:e)}let r=Array.from(n.values()).sort((e,t)=>(t.startedAt??0)-(e.startedAt??0)),i=oi(r);v=r;let a=e&&typeof e==`object`?e.stats:null;a&&(y=o(a,v)),ci(),i===x&&b||(x=i,b=Date.now(),q()),K()}function ui(e){let t=ai(e);t&&(x=oi(v),b=Date.now(),q(),ii(t),ci())}function di(e){let t=e&&typeof e==`object`?e:null,n=t?.run&&typeof t.run==`object`?t.run:null,r=typeof t?.id==`string`?t.id:typeof n?.id==`string`?n.id:``;if(!r)return;v=v.filter(e=>e.id!==r),x=oi(v),b=Date.now(),q();let i=document.querySelector(`[data-run-row-id="${CSS.escape(r)}"]`);i&&i.remove(),ci(),H(),U(),W()}function ea(){if(w!==null&&(window.clearInterval(w),w=null),T!==null&&(window.clearTimeout(T),T=null),C){let e=C;C=null,e.onopen=null,e.onmessage=null,e.onerror=null,e.onclose=null;try{e.close()}catch{}}}function ta(){D&&=(D.close(),null),O!==null&&(window.clearTimeout(O),O=null)}function na(){ea(),ta(),Y()}function ra(){if(ea(),ta(),!h.live||typeof WebSocket>`u`)ia();else try{let e=window.location.protocol===`https:`?`wss:`:`ws:`,t=new WebSocket(`${e}//${window.location.host}/api/ws`);C=t;let n=!1;t.onopen=()=>{if(C!==t)try{t.close()}catch{}else n=!0,S=`ws`,E=2e3,Y(),J(),w=window.setInterval(()=>{if(C===t&&t.readyState===WebSocket.OPEN)try{t.send(`ping`)}catch{}},25e3)},t.onmessage=e=>{if(C===t&&typeof e.data==`string`)try{let t=JSON.parse(e.data),n=typeof t?.event==`string`?t.event:``,r=t&&`data`in t?t.data:t;if(n===`pong`)return;n===`snapshot`?li(r):n===`run_started`||n===`run_progress`||n===`run_finished`?ui(r):n===`run_removed`&&di(r)}catch{}},t.onerror=()=>{if(C===t)try{t.close()}catch{}},t.onclose=e=>{if(C===t){if(w!==null&&(window.clearInterval(w),w=null),C=null,!h.live)S=`paused`,J();else if(e.code===1008)ta(),Y(),S=`unauthorized`,J(),v.length===0&&ue(`WebSocket /api/ws closed with code 1008 (unauthorized).`);else if(S=`poll`,J(),ia(),n){let e=E;E=Math.min(3e4,E*2),T=window.setTimeout(()=>{T=null,h.live&&S!==`ws`&&S!==`unauthorized`&&ra()},e)}}}}catch{ia()}}function ia(){if(ta(),!h.live||typeof EventSource>`u`)S=h.live?`poll`:`paused`,J(),h.live&&si();else try{let e=new EventSource(`/api/events`);D=e,e.addEventListener(`open`,()=>{D!==e||S===`ws`?e.close():(S=`sse`,se=2e3,Y(),J())});let t=t=>{if(D===e)try{li(JSON.parse(t.data))}catch{}};e.addEventListener(`snapshot`,t),e.addEventListener(`message`,t);let n=t=>{if(D===e)try{ui(JSON.parse(t.data))}catch{}};e.addEventListener(`run_started`,n),e.addEventListener(`run_progress`,n),e.addEventListener(`run_finished`,n),e.addEventListener(`run_removed`,t=>{if(D===e)try{di(JSON.parse(t.data))}catch{}}),e.addEventListener(`heartbeat`,()=>{D===e&&S!==`sse`&&(S=`sse`,J())}),e.addEventListener(`error`,()=>{if(e.close(),D===e&&(D=null),!h.live||S===`ws`)return;S=`poll`,J(),si();let t=se;se=Math.min(3e4,se*2),O=window.setTimeout(()=>{O=null,h.live&&S!==`ws`&&(X(),Z(!1))},t)})}catch{S=`poll`,J(),si()}}function X(){na(),h.live?ra():(S=`paused`,J())}async function aa(){try{let e=await fetch(`/api/stats`,{cache:`no-store`});if(!e.ok)return;let t=await e.json();y=o(t,v),H()}catch{}}async function Z(e=!1){try{let t=await fetch(`/api/runs`,{cache:`no-store`,headers:ie()});if(t.status===401||t.status===403){na(),S=`unauthorized`,J(),ue(`GET /api/runs returned HTTP ${t.status} (unauthorized).`);return}if(!t.ok)throw Error(`HTTP ${t.status}`);let n=await t.json(),r=s(n),i=oi(r),a=i!==x;v=r,(S===`unauthorized`||S===`disconnected`)&&(S=h.live?`poll`:`paused`,J()),(a||e||!b)&&(x=i,b=Date.now(),q(),K())}catch(e){let n=e instanceof Error?e.message:String(e);S!==`ws`&&S!==`sse`&&(S=`disconnected`,J()),P.innerHTML=`<div class="Box">
          <div class="Box-header d-flex flex-items-center flex-justify-between flex-wrap gap-2">
            <div class="f5 text-bold color-fg-danger">Disconnected</div>
            <span class="ci-status-pill ci-status-pill--danger">Fetch failed</span>
          </div>
          <div class="Box-row p-4">
            <p class="f5 color-fg-danger mb-3">Failed to fetch <code>/api/runs</code>: ${t(n)}</p>
            <button type="button" id="btn-retry-runs" class="btn btn-sm">Retry</button>
          </div>
        </div>`,document.getElementById(`btn-retry-runs`)?.addEventListener(`click`,()=>{Z(!0),h.live&&X()})}finally{h.live&&S!==`ws`&&S!==`sse`&&S!==`unauthorized`&&si()}}var Q=!1,oa=!1;async function sa(e){let t=await fetch(e,{cache:`no-store`,headers:ie()});if(!t.ok)return{ok:!1,status:t.status,data:null};let n=await t.json();return{ok:!0,status:t.status,data:n}}function ca(e){return`<${e} class="px-2 py-2">
        <div class="f6 color-fg-muted mb-2">Requires a Bearer token</div>
        <button type="button" class="btn btn-sm" data-action="set-ci-token">${ae()?`Update API token`:`Set API token`}</button>
      </${e}>`}async function $(){let[e,t]=await Promise.allSettled([sa(`/api/repos`),sa(`/api/targets`)]);e.status===`fulfilled`&&e.value.ok&&Array.isArray(e.value.data?.repos)?(Q=!1,g=e.value.data.repos,U()):e.status===`fulfilled`&&(e.value.status===401||e.value.status===403)?(Q=!0,g=[],nt.textContent=`-`,A.innerHTML=ca(`li`)):(Q=!1,A.innerHTML=`<li class="f6 color-fg-danger px-2 py-1">Failed to load /api/repos</li>`),t.status===`fulfilled`&&t.value.ok&&t.value.data?.targets?(oa=!1,_=t.value.data.targets,W()):t.status===`fulfilled`&&(t.value.status===401||t.value.status===403)?(oa=!0,_={},at.textContent=`-`,j.innerHTML=ca(`div`)):(oa=!1,j.innerHTML=`<div class="f6 color-fg-danger px-2 py-1">Failed to load /api/targets</div>`)}document.addEventListener(`click`,e=>{if(e.defaultPrevented||e.metaKey||e.ctrlKey||e.shiftKey||e.altKey||e.button!==0)return;let t=e.target;if(t?.closest(`[data-action="set-ci-token"]`)){e.preventDefault(),le();return}let n=t?.closest(`a`);if(n){if(n.dataset.navReset===`true`)e.preventDefault(),V({repo:``,target:``,status:`all`,sha:``,branch:``,q:``,sort:``,view:`list`});else if(n.dataset.navRepo!==void 0)e.preventDefault(),V({repo:n.dataset.navRepo,sha:``,branch:``});else if(n.dataset.navTarget!==void 0)e.preventDefault(),V({target:n.dataset.navTarget});else if(n.dataset.navSha!==void 0)e.preventDefault(),V({sha:n.dataset.navSha,repo:``,branch:``});else if(n.dataset.navBranch!==void 0)e.preventDefault(),V({branch:n.dataset.navBranch});else if(n.dataset.navStatus!==void 0){e.preventDefault();let t=n.dataset.navStatus;V({status:[`success`,`failure`,`running`,`queued`,`cancelled`].includes(t)?t:`all`})}else if(n.dataset.stateFilter!==void 0)e.preventDefault(),V({status:n.dataset.stateFilter||`all`});else if(n.dataset.viewMode!==void 0)e.preventDefault(),V({view:n.dataset.viewMode===`grouped`?`grouped`:`list`});else if(n.dataset.navSort!==void 0)e.preventDefault(),V({sort:h.sort===`duration`?``:`duration`});else if(n.dataset.clearKey){e.preventDefault();let t=n.dataset.clearKey;t===`repo`?V({repo:``}):t===`target`?V({target:``}):t===`sha`?V({sha:``}):t===`branch`?V({branch:``}):t===`status`?V({status:`all`}):t===`sort`&&V({sort:``})}}}),M.addEventListener(`change`,()=>{V({target:M.value})}),lt.addEventListener(`input`,()=>{h={...h,q:lt.value},ri();let e=m(h);e!==window.location.pathname+window.location.search&&(R?window.history.replaceState(h,``,e):(R=!0,window.history.pushState(h,``,e))),z!==null&&window.clearTimeout(z),z=window.setTimeout(()=>{R=!1,z=null},2e3)}),lt.addEventListener(`blur`,()=>{R=!1}),en.addEventListener(`click`,()=>{let e=!h.live;V({live:e},!0),e?X():(na(),S=`paused`,J())}),dt.addEventListener(`click`,()=>{k=5,Z(!0),aa(),$()}),window.addEventListener(`popstate`,()=>{let e=h.live;h=oe(),rr(),K(),h.live!==e&&(h.live?X():(na(),S=`paused`,J()))}),window.setInterval(()=>{q(),h.live&&S===`poll`&&k>1&&(k--,J());let e=Date.now();document.querySelectorAll(`[data-live-started]`).forEach(t=>{let n=Number(t.dataset.liveStarted);Number.isFinite(n)&&n>0&&(t.textContent=r(Math.max(0,e-n)))})},1e3),rr(),$(),aa(),Z(!0),h.live&&X();