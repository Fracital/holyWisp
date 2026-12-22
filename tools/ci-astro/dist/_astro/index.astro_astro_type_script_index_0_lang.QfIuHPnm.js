import{a as e,b as t,c as n,d as r,f as i,g as a,h as o,l as s,m as c,n as ee,o as l,p as u,r as te,s as d,t as f,u as ne,v as re}from"./icons.DwbTCHah.js";function ie(){let e=new URLSearchParams(window.location.search),t=(e.get(`status`)||`all`).toLowerCase(),n=[`all`,`success`,`failure`,`running`,`queued`,`cancelled`].includes(t)?t:`all`;return{repo:e.get(`repo`)||``,target:e.get(`target`)||``,status:n,sha:e.get(`sha`)||``,branch:e.get(`branch`)||``,q:e.get(`q`)||``,sort:e.get(`sort`)===`duration`?`duration`:``,view:e.get(`view`)===`grouped`?`grouped`:`list`,live:e.get(`live`)!==`0`}}function p(e){let t={...m,...e},n=new URLSearchParams;t.repo&&n.set(`repo`,t.repo),t.target&&n.set(`target`,t.target),t.status&&t.status!==`all`&&n.set(`status`,t.status),t.sha&&n.set(`sha`,t.sha),t.branch&&n.set(`branch`,t.branch),t.q.trim()&&n.set(`q`,t.q.trim()),t.sort===`duration`&&n.set(`sort`,`duration`),t.view===`grouped`&&n.set(`view`,`grouped`),t.live||n.set(`live`,`0`);let r=n.toString();return r?`/?${r}`:`/`}var m=ie(),h=[],g={},_=[],v=null,y=null,b=``,x=m.live?`poll`:`paused`,S=null,C=null,w=null,T=2e3,E=null,D=null,O=2e3,k=null,A=5;function ae(){try{return(localStorage.getItem(`hw-ci-token`)||``).trim()}catch{return``}}function oe(){let e=ae();return e?{Authorization:`Bearer ${e}`}:{}}function se(){let e=ae(),t=window.prompt(`Enter holyWisp CI Bearer token (leave empty to clear):`,e);if(t!==null){try{let e=t.trim();e?localStorage.setItem(`hw-ci-token`,e):localStorage.removeItem(`hw-ci-token`)}catch{}$(!0),na(),ra(),m.live&&Q()}}function ce(e){let n=!!ae();N.innerHTML=`<div class="Box">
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
      </div>`,document.getElementById(`btn-set-ci-token`)?.addEventListener(`click`,se),document.getElementById(`btn-retry-runs`)?.addEventListener(`click`,()=>{$(!0),m.live&&Q()})}var le=document.getElementById(`sidebar-toggle`),ue=document.getElementById(`sidebar-toggle-hint`),de=document.getElementById(`sidebar-nav`),et=document.getElementById(`repo-list`),tt=document.getElementById(`repos-count`),nt=document.getElementById(`all-runs-count`),rt=document.getElementById(`filter-all-repos`),it=document.getElementById(`targets-list`),at=document.getElementById(`targets-count`),j=document.getElementById(`target-select`),ot=document.getElementById(`runs-heading`),st=document.getElementById(`active-filter-chips`),M=document.getElementById(`context-panel-root`),N=document.getElementById(`runs-root`),P=document.getElementById(`last-updated`),F=document.getElementById(`runs-search`),ct=document.getElementById(`runs-search-count`),lt=document.getElementById(`btn-refresh`),ut=document.getElementById(`btn-live-toggle`),I=document.getElementById(`live-toggle-dot`),L=document.getElementById(`live-toggle-label`),dt=document.querySelectorAll(`[data-state-filter]`),en=document.querySelectorAll(`[data-view-mode]`),tn=document.getElementById(`stat-total`),nn=document.getElementById(`stat-passed`),rn=document.getElementById(`stat-failed`),an=document.getElementById(`stat-active`),on=document.getElementById(`stat-queued`),sn=document.getElementById(`stat-median`),cn=document.getElementById(`stat-median-link`),ln=document.getElementById(`stat-busiest`),R=document.getElementById(`stat-busiest-link`),z=!1,B=null,un=null;function V(e){le.setAttribute(`aria-expanded`,e?`true`:`false`),ue.textContent=e?`Hide`:`Show`,de.hidden=window.innerWidth<=900&&!e}le.addEventListener(`click`,()=>{V(le.getAttribute(`aria-expanded`)!==`true`)});var dn=window.matchMedia?window.matchMedia(`(max-width: 900px)`):null;function er(){window.innerWidth<=900?V(!1):V(!0)}er(),dn&&typeof dn.addEventListener==`function`&&dn.addEventListener(`change`,er),window.addEventListener(`resize`,()=>{window.innerWidth>900&&de.hidden&&V(!0)});function H(e,t=!1){z=!1;let n={...m,...e},r=p(n);m=n,t?window.history.replaceState(m,``,r):window.history.pushState(m,``,r),tr(),q()}function tr(){F.value=m.q,dt.forEach(e=>{let t=e.dataset.stateFilter||`all`,n=t===m.status;e.classList.toggle(`selected`,n),n?e.setAttribute(`aria-current`,`page`):e.removeAttribute(`aria-current`),e.href=p({status:t})}),en.forEach(e=>{let t=e.dataset.viewMode===`grouped`?`grouped`:`list`,n=t===m.view;e.classList.toggle(`selected`,n),n?e.setAttribute(`aria-current`,`page`):e.removeAttribute(`aria-current`),e.href=p({view:t})}),X()}function nr(e){let t=new Set;for(let n of e.targets)n.name&&t.add(n.name);for(let n of e.steps)for(let e of n.targets)e.name&&t.add(e.name);return Array.from(t)}function rr(e,t){if(!t)return!0;let n=t.toLowerCase();return!!(nr(e).some(e=>e.toLowerCase()===n)||e.stepsSummary&&e.stepsSummary.toLowerCase().includes(n))}function ir(e){if(!u(e.effectiveState))return null;let t=e.steps.find(e=>e.status===`running`||e.status===`in_progress`);if(t)return{name:t.name,status:t.status};let n=e.steps.find(e=>e.status===`queued`||e.status===`pending`);return n?{name:n.name,status:n.status}:null}function ar(e){let t=m.q.trim().toLowerCase(),n=e.filter(e=>{if(m.repo&&e.repo!==m.repo&&e.slug!==m.repo||m.target&&!rr(e,m.target))return!1;if(m.sha){let t=m.sha.toLowerCase();if(!e.sha||!e.sha.toLowerCase().startsWith(t))return!1}if(m.branch&&e.branch!==m.branch)return!1;let n=d(e.effectiveState);if(m.status===`success`&&n!==`success`||m.status===`failure`&&n!==`failure`||m.status===`running`&&n!==`running`||m.status===`queued`&&n!==`queued`||m.status===`cancelled`&&n!==`cancelled`)return!1;if(t){let r=nr(e).join(` `);if(!`${e.id} ${e.repo} ${e.slug} ${e.branch} ${e.sha} ${e.runner} ${e.effectiveState} ${n} ${e.event} ${e.stepsSummary} ${r}`.toLowerCase().includes(t))return!1}return!0});return m.sort===`duration`?[...n].sort((e,t)=>(t.durationMs??-1)-(e.durationMs??-1)):n}function or(e){if(!e)return``;let t=h.find(t=>t.fullName===e||t.slug===e);return t?t.fullName:e}function U(){let e=v??n(_);tn.textContent=String(e.totalRuns),nn.textContent=String(e.passed),rn.textContent=String(e.failed),an.textContent=String(e.active),on.textContent=String(e.queued),sn.textContent=r(e.medianDurationMs)||`-`,m.sort===`duration`?cn.setAttribute(`aria-current`,`page`):cn.removeAttribute(`aria-current`),cn.href=p({sort:m.sort===`duration`?``:`duration`});let t=or(e.busiestRepo);t?(ln.textContent=`${t} (${e.busiestRepoCount})`,R.href=`/?repo=${encodeURIComponent(t)}`,R.dataset.navRepo=t):(ln.textContent=`-`,R.href=`/`,delete R.dataset.navRepo)}function W(){let e=new Map;for(let t of _)e.set(t.repo,(e.get(t.repo)||0)+1);nt.textContent=String(v?.totalRuns??_.length),tt.textContent=String(h.length),!m.repo&&!m.target&&!m.sha&&!m.branch&&!m.sort&&m.status===`all`?rt.setAttribute(`aria-current`,`page`):rt.removeAttribute(`aria-current`),et.innerHTML=h.length===0?`<li class="f6 color-fg-muted px-2 py-1">No repositories configured.</li>`:h.map(n=>{let r=m.repo===n.fullName||m.repo===n.slug,i=typeof v?.byRepo?.[n.slug]==`number`?v.byRepo[n.slug]:typeof n.runCount==`number`?n.runCount:e.get(n.fullName)??0,a=p({repo:n.fullName,sha:``,branch:``}),o=t(`${n.fullName} (${n.defaultBranch}) - steps: ${n.steps}`);return`<li>
            <a href="${t(a)}" class="ci-nav-item" data-nav-repo="${t(n.fullName)}" ${r?`aria-current="page"`:``} title="${o}">
              ${f(`repo`,15,n.exists?`color-fg-muted`:`color-fg-danger`)}
              <span class="ci-nav-label">${t(n.fullName)}</span>
              <span class="Counter ci-tabular">${i}</span>
            </a>
          </li>`}).join(``)}function sr(e,t){let n=[];return t.native&&n.push(`native`),t.sandbox&&n.push(`bwrap`),t.mingw&&n.push(`mingw`),t.wine&&n.push(`wine`),t.gcc&&n.push(`gcc`),t.osxcross&&n.push(`osxcross`),t.zig&&n.push(`zig`),t.qemu&&n.push(`qemu`),t.dmgStaged&&n.push(`dmg`),t.xnuMetalAvailable&&n.push(`xnu`),n.length?n.join(`+`):e}function cr(){let e=new Map,t=new Set(Object.keys(g||{}));if(v?.byTarget)for(let e of Object.keys(v.byTarget))t.add(e);for(let e of _)for(let n of nr(e))t.add(n);for(let n of t)if(v?.byTarget&&typeof v.byTarget[n]==`number`)e.set(n,v.byTarget[n]);else{let t=0;for(let e of _)rr(e,n)&&t++;e.set(n,t)}return e}function G(){let e=Object.entries(g||{}),n=e.filter(([,e])=>e.available).length;at.textContent=e.length?`${n}/${e.length}`:`0`;let r=cr(),i=Array.from(r.entries()).filter(([,e])=>e>0).map(([e])=>e);i.length>0?(j.disabled=!1,j.innerHTML=`<option value="">All targets</option>`+i.map(e=>{let n=r.get(e)||0;return`<option value="${t(e)}" ${m.target===e?`selected`:``}>${t(e)} (${n})</option>`}).join(``)):(j.disabled=!0,j.innerHTML=`<option value="">All targets (0 tagged)</option>`),it.innerHTML=e.length===0?`<div class="f6 color-fg-muted px-2 py-1">No targets reported.</div>`:e.map(([e,n])=>{let i=n.available?`ci-engine-dot--ok`:`ci-engine-dot--err`,a=sr(e,n),o=r.get(e)??n.runCount??0,s=m.target===e;if(o===0&&!s)return`<span class="ci-target-row" aria-disabled="true" title="${t(`${e} (${a}) - 0 runs`)}">
              <span class="ci-target-name">
                <span class="ci-engine-dot ${i}"></span>
                <span>${t(e)}</span>
              </span>
              <span class="d-inline-flex flex-items-center gap-1">
                <span class="ci-target-detail">${t(a)}</span>
                <span class="Counter ci-tabular">0</span>
              </span>
            </span>`;let c=p({target:s?``:e});return`<a href="${t(c)}" class="ci-target-row" data-nav-target="${t(s?``:e)}" ${s?`aria-current="page"`:``} title="${t(`Filter runs by ${e} (${o} runs, ${a})`)}">
            <span class="ci-target-name">
              <span class="ci-engine-dot ${i}"></span>
              <span>${t(e)}</span>
            </span>
            <span class="d-inline-flex flex-items-center gap-1">
              <span class="ci-target-detail">${t(a)}</span>
              <span class="Counter ci-tabular">${o}</span>
            </span>
          </a>`}).join(``)}function lr(){let e=[];m.repo&&e.push(`<a href="${t(p({repo:``}))}" class="Label Label--accent ci-badge-link" data-clear-key="repo" title="Clear repository filter">repo: ${t(m.repo)} ${f(`x`,11,`ml-1`)}</a>`),m.target&&e.push(`<a href="${t(p({target:``}))}" class="Label Label--accent ci-badge-link" data-clear-key="target" title="Clear target filter">target: ${t(m.target)} ${f(`x`,11,`ml-1`)}</a>`),m.sha&&e.push(`<a href="${t(p({sha:``}))}" class="Label Label--accent ci-badge-link ci-mono" data-clear-key="sha" title="Clear commit filter">commit: ${t(re(m.sha))} ${f(`x`,11,`ml-1`)}</a>`),m.branch&&e.push(`<a href="${t(p({branch:``}))}" class="Label Label--accent ci-badge-link" data-clear-key="branch" title="Clear branch filter">branch: ${t(m.branch)} ${f(`x`,11,`ml-1`)}</a>`),m.status!==`all`&&e.push(`<a href="${t(p({status:`all`}))}" class="Label Label--secondary ci-badge-link" data-clear-key="status" title="Clear status filter">status: ${t(m.status)} ${f(`x`,11,`ml-1`)}</a>`),m.sort===`duration`&&e.push(`<a href="${t(p({sort:``}))}" class="Label Label--secondary ci-badge-link" data-clear-key="sort" title="Clear sort">sort: duration ${f(`x`,11,`ml-1`)}</a>`),st.innerHTML=e.join(``)}function ur(n){if(m.sha){let e=_.filter(e=>e.sha&&e.sha.toLowerCase().startsWith(m.sha.toLowerCase())),n=e[0]?.sha||m.sha,r=Array.from(new Set(e.map(e=>e.repo))),i=Array.from(new Set(e.map(e=>e.branch).filter(Boolean))),a=e.filter(e=>e.effectiveState===`success`).length,o=e.filter(e=>e.effectiveState===`failure`||e.effectiveState===`error`).length,s=e.filter(e=>u(e.effectiveState)).length;M.style.display=`block`,M.innerHTML=`<section class="ci-context-panel" aria-label="Commit runs overview">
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
        </section>`,document.getElementById(`btn-copy-commit-sha`)?.addEventListener(`click`,async e=>{let t=e.currentTarget;try{await navigator.clipboard.writeText(n),t.textContent=`Copied`,window.setTimeout(()=>{t.textContent=`Copy SHA`},1500)}catch{}})}else if(m.repo){let n=h.find(e=>e.fullName===m.repo||e.slug===m.repo),a=_.filter(e=>e.repo===m.repo||e.slug===m.repo),o=a[0]||null,s=a.slice(0,10),c=new Set;for(let e of s)for(let t of e.targets)c.add(t.name);let l=Array.from(c),u=``;if(l.length>0){let n=l.map(n=>{let i=s.map(i=>{let a=i.targets.find(e=>e.name===n);return a?`<a href="/runs/${encodeURIComponent(i.id)}" class="ci-matrix-dot-link" title="${t(`${n} on #${i.id} (${re(i.sha)}): ${a.status} (${r(a.durationMs)})`)}">${e(a.status,14)}</a>`:`<span class="color-fg-muted" title="Not run">-</span>`}).join(``),a=s.map(e=>e.targets.find(e=>e.name===n)).find(Boolean),o=a?a.status:`unknown`;return`<tr>
                <td class="ci-mono text-bold"><a href="${t(p({target:n}))}" class="ci-meta-link" data-nav-target="${t(n)}">${t(n)}</a></td>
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
            </div>`:`<div class="f6 color-fg-muted mt-2">No runs recorded yet for this repository.</div>`;M.style.display=`block`,M.innerHTML=`<section class="ci-context-panel" aria-label="Repository overview">
          <div class="ci-context-header">
            <div class="d-flex flex-items-center flex-wrap gap-2">
              ${f(`repo`,16,`color-fg-muted`)}
              <span class="f4 text-bold">${t(n?.fullName||m.repo)}</span>
              ${n?.defaultBranch?`<span class="branch-name f6">${t(n.defaultBranch)}</span>`:``}
              ${n?.steps?`<span class="f6 color-fg-muted ci-mono">${t(n.steps)}</span>`:``}
            </div>
            <a href="/" class="btn btn-sm" data-nav-reset="true">All workflow runs</a>
          </div>
          <div class="ci-context-body">
            ${te}
            ${u}
          </div>
        </section>`}else if(m.target){let e=g[m.target],r=n.filter(e=>e.effectiveState===`success`||e.effectiveState===`passed`).length,i=n.filter(e=>e.effectiveState===`failure`||e.effectiveState===`failed`||e.effectiveState===`error`||e.effectiveState===`timed_out`).length,a=_.filter(e=>u(e.effectiveState)&&!e.hasTargets).length,o=e?sr(m.target,e):`build target`;M.style.display=`block`,M.innerHTML=`<section class="ci-context-panel" aria-label="Target overview">
          <div class="ci-context-header">
            <div class="d-flex flex-items-center flex-wrap gap-2">
              ${f(`cpu`,16,`color-fg-muted`)}
              <span class="f4 text-bold ci-mono">${t(m.target)}</span>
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
        </section>`}else M.style.display=`none`,M.innerHTML=``}function dr(n,a=!1){let o=`/runs/${encodeURIComponent(n.id)}`,s=n.effectiveState,c=d(s),u=ir(n),ie=u?`<span class="ci-live-step-text">${t(u.name)} (${t(l(u.status).toLowerCase())})</span>`:``,m=n.targets.length?n.targets.map(e=>`<a href="${t(p({target:e.name}))}" class="${ee(e.status)} f6 ci-mono ci-badge-link" data-nav-target="${t(e.name)}" title="View runs for target ${t(e.name)} (${t(l(e.status))})">${t(e.name)}</a>`).join(``):``,h=n.runner?`<span class="ci-runner-chip" title="Runner: ${t(n.runner)}">${f(`server`,11)}<span>${t(n.runner)}</span></span>`:``,g=n.stepsSummary?`<span class="ci-steps-inline" title="Steps: ${t(n.stepsSummary)}">${t(n.stepsSummary.replace(/,/g,` / `))}</span>`:``,_=c===`failure`?`ci-run-error-line--danger`:`ci-run-error-line--muted`,v=n.error?`<div class="ci-run-error-line ${_}" title="${t(n.error)}">${t(n.error)}</div>`:``,y=c===`running`&&n.startedAt&&n.durationMs===null,b=y&&n.startedAt?Math.max(0,Date.now()-n.startedAt):n.durationMs,x=r(b),S=y&&n.startedAt?`data-live-started="${n.startedAt}"`:``,C=i(n.startedAt),w=ne(n.startedAt),T=a?``:`<a href="${t(p({repo:n.repo,sha:``,branch:``}))}" class="ci-run-title" data-nav-repo="${t(n.repo)}" title="${t(n.repo)}">${t(n.repo)}</a>`,E=n.sha?`<a href="${t(p({sha:n.sha,repo:``,branch:``}))}" class="ci-icon-text ci-mono ci-meta-link" data-nav-sha="${t(n.sha)}" title="View all runs for commit ${t(n.sha)}">
            ${f(`git-commit`,12)}
            <span>${t(re(n.sha))}</span>
          </a>`:``,D=n.branch?`<a href="${t(p({branch:n.branch}))}" class="branch-name ci-icon-text ci-badge-link ci-branch-chip" data-nav-branch="${t(n.branch)}" title="Filter by branch ${t(n.branch)}">
            ${f(`git-branch`,12)}
            <span>${t(n.branch)}</span>
          </a>`:``,O=c===`success`||c===`failure`||c===`running`||c===`queued`||c===`cancelled`?c:`all`,k=p({status:O}),A=x?`<span class="ci-icon-text ci-mono" title="Duration">
            ${f(`clock`,12,`color-fg-muted`)}
            <span ${S}>${t(x)}</span>
          </span>`:`<span></span>`;return`<div class="ci-run-status-col">${e(s,16)}</div>
      <div class="ci-run-body">
        <div class="ci-run-line1">
          ${T}
          <a href="${o}" class="${a?`ci-run-title ci-mono`:`ci-run-id-link`}">#${t(n.id)}</a>
          <a href="${t(k)}" class="${te(s)}" data-nav-status="${t(O)}">${t(l(s))}</a>
          ${ie}
        </div>
        <div class="ci-run-meta">
          ${D}
          ${E}
          ${h}
          ${n.event?`<span class="ci-event-meta">${t(n.event)}</span>`:``}
          ${n.sandboxed===!0?`<span class="ci-event-meta" title="Bubblewrap sandboxed">bwrap</span>`:``}
          ${m}
          ${g}
        </div>
        ${v}
      </div>
      <div class="ci-run-right">
        ${A}
        <span class="f6 color-fg-muted" title="${t(w)}">${t(C)}</span>
        <a href="${o}" class="ci-run-chevron" aria-label="Open run ${t(n.id)}" title="Open run #${t(n.id)}">${f(`chevron-right`,15)}</a>
      </div>`}function ei(e,n=!1){return e.map(e=>`<div class="Box-row ci-run-row" data-run-row-id="${t(e.id)}" data-run-state="${t(d(e.effectiveState))}" data-hide-repo="${n?`1`:`0`}">${dr(e,n)}</div>`).join(``)}function K(e){let n=0,r=0,i=0,a=0,o=0;for(let t of e){let e=d(t.effectiveState);e===`success`?n++:e===`failure`?r++:e===`running`?i++:e===`queued`?a++:e===`cancelled`&&o++}return`<div class="d-inline-flex flex-items-center flex-wrap gap-1 f6">
        <a href="${t(p({status:`success`}))}" class="ci-count-link ci-count-link--success" data-nav-status="success">${n} passed</a>
        <a href="${t(p({status:`failure`}))}" class="ci-count-link ci-count-link--danger" data-nav-status="failure">${r} failed</a>
        <a href="${t(p({status:`running`}))}" class="ci-count-link ci-count-link--attention" data-nav-status="running">${i} running</a>
        ${a>0?`<a href="${t(p({status:`queued`}))}" class="ci-count-link" data-nav-status="queued">${a} queued</a>`:``}
        ${o>0?`<a href="${t(p({status:`cancelled`}))}" class="ci-count-link" data-nav-status="cancelled">${o} cancelled</a>`:``}
      </div>`}function ti(){ot.textContent=m.sha?`Commit ${re(m.sha)}`:m.repo?m.repo:m.target?`Target ${m.target}`:`All workflow runs`,lr();let n=ar(_);if(ur(n),ct.textContent=m.q.trim()?`${n.length} match${n.length===1?``:`es`}`:``,n.length===0)N.innerHTML=`<div class="Box">
          <div class="Box-header d-flex flex-items-center flex-justify-between flex-wrap gap-2">
            <div id="runs-header-summary" class="f5 text-bold">0 workflow runs</div>
            <div id="runs-header-counts">${K([])}</div>
          </div>
          <div class="blankslate p-5 text-center">
            ${f(`workflow`,24,`color-fg-muted mb-2`)}
            <h3 class="blankslate-heading f4">No workflow runs match this filter</h3>
            <p class="color-fg-muted f5 mt-1">Trigger a build via webhook or <code>holywisp ci trigger</code>, or <a href="/" data-nav-reset="true">reset filters</a>.</p>
          </div>
        </div>`;else if(m.view===`grouped`){let r=new Map;for(let e of n){let t=r.get(e.repo)||[];t.push(e),r.set(e.repo,t)}let i=Array.from(r.entries()).map(([n,r])=>{let i=r[0];return`<details class="Box" open>
              <summary class="Box-header ci-repo-group-summary" style="cursor:pointer;list-style:none">
                <div class="d-flex flex-items-center gap-2">
                  ${e(i.effectiveState,16)}
                  ${f(`repo`,15,`color-fg-muted`)}
                  <a href="${t(p({repo:n}))}" class="f5 text-bold ci-heading-link" data-nav-repo="${t(n)}">${t(n)}</a>
                  <span class="Counter ci-tabular">${r.length}</span>
                </div>
                ${K(r)}
              </summary>
              ${ei(r,!0)}
            </details>`}).join(``);N.innerHTML=`<div class="d-flex flex-items-center flex-justify-between flex-wrap gap-2 mb-2 f6 color-fg-muted">
          <span id="runs-header-summary">${n.length} run${n.length===1?``:`s`} across ${r.size} repositor${r.size===1?`y`:`ies`}</span>
          <div id="runs-header-counts">${K(n)}</div>
        </div>
        <div class="ci-repo-groups">${i}</div>`}else N.innerHTML=`<div class="Box">
        <div class="Box-header d-flex flex-items-center flex-justify-between flex-wrap gap-2">
          <div id="runs-header-summary" class="f5 text-bold ci-tabular">${n.length} workflow run${n.length===1?``:`s`}</div>
          <div id="runs-header-counts">${K(n)}</div>
        </div>
        <div id="runs-rows-container">
          ${ei(n,!1)}
        </div>
      </div>`}function q(){U(),W(),G(),ti()}function ni(e){U(),W(),G();let t=ar(_),n=document.getElementById(`runs-header-summary`),r=document.getElementById(`runs-header-counts`);n&&m.view===`list`&&(n.textContent=`${t.length} workflow run${t.length===1?``:`s`}`),r&&(r.innerHTML=K(t));let i=document.querySelector(`[data-run-row-id="${CSS.escape(e.id)}"]`),a=t.some(t=>t.id===e.id);if(i){if(!a)i.remove();else{let t=i.dataset.hideRepo===`1`;i.dataset.runState=d(e.effectiveState),i.innerHTML=dr(e,t)}return}let o=document.getElementById(`runs-rows-container`);if(a&&o&&m.view===`list`){let t=document.createElement(`div`);t.className=`Box-row ci-run-row`,t.dataset.runRowId=e.id,t.dataset.runState=d(e.effectiveState),t.dataset.hideRepo=`0`,t.innerHTML=dr(e,!1),o.prepend(t)}else ti()}function ri(e){let t=e&&typeof e==`object`&&`run`in e?e.run:e,n=c(t);if(!n.id)return null;let r=t&&typeof t==`object`&&`step`in t?a(t.step):null,i=_.findIndex(e=>e.id===n.id);if(i!==-1){let e=_[i],t=n.steps.length>0?n.steps:[...e.steps];if(r){let e=t.findIndex(e=>e.name===r.name);e===-1?t.push(r):t[e]=r}return _[i]={...e,...n,repo:n.repo&&n.repo!==`unknown`?n.repo:e.repo,slug:n.slug||e.slug,sha:n.sha||e.sha,branch:n.branch||e.branch,runner:n.runner||e.runner,event:n.event||e.event,sandboxed:n.sandboxed===null?e.sandboxed:n.sandboxed,startedAt:n.startedAt??e.startedAt,finishedAt:n.finishedAt??e.finishedAt,heartbeatAt:n.heartbeatAt??e.heartbeatAt,durationMs:n.durationMs??e.durationMs,stepsSummary:n.stepsSummary||(t.length>0?t.map(e=>e.name).join(`,`):e.stepsSummary),steps:t,targets:n.targets.length>0?n.targets:e.targets,hasTargets:n.targets.length>0||e.hasTargets},_[i]}return r&&n.steps.length===0&&(n.steps=[r],n.stepsSummary=r.name),_.unshift(n),n}function J(e){return e.slice(0,60).map(e=>`${e.id}:${e.effectiveState}:${e.durationMs??``}:${e.steps.map(e=>e.status).join(`,`)}:${e.targets.length}`).join(`|`)}function Y(){y?(P.textContent=`Updated ${i(y)}`,P.title=ne(y)):(P.textContent=`Waiting for data...`,P.title=``)}function X(){ut.setAttribute(`aria-pressed`,m.live?`true`:`false`),m.live?x===`ws`?(I.className=`ci-engine-dot ci-engine-dot--ok`,L.textContent=`Live (WS)`):x===`sse`?(I.className=`ci-engine-dot ci-engine-dot--ok`,L.textContent=`Live (SSE)`):x===`unauthorized`?(I.className=`ci-engine-dot ci-engine-dot--err`,L.textContent=`Unauthorized`):x===`disconnected`?(I.className=`ci-engine-dot ci-engine-dot--err`,L.textContent=`Disconnected`):(I.className=`ci-engine-dot ci-engine-dot--busy`,L.textContent=`Live (poll ${A}s)`):(I.className=`ci-engine-dot`,L.textContent=`Paused`)}function Z(){k!==null&&(window.clearTimeout(k),k=null)}function ii(){Z(),m.live&&x!==`ws`&&x!==`sse`&&x!==`unauthorized`&&(A=5,X(),k=window.setTimeout(()=>{$(!1)},5e3))}function ai(){un===null&&(un=window.setTimeout(()=>{un=null,na(),ra()},300))}function oi(e){let t=s(e);if(t.length===0)return;let n=new Map;for(let e of _)n.set(e.id,e);for(let e of t){let t=n.get(e.id);n.set(e.id,t?{...t,...e,steps:e.steps.length>0?e.steps:t.steps,targets:e.targets.length>0?e.targets:t.targets}:e)}let r=Array.from(n.values()).sort((e,t)=>(t.startedAt??0)-(e.startedAt??0)),i=J(r);_=r;let a=e&&typeof e==`object`?e.stats:null;a&&(v=o(a,_)),ai(),i===b&&y||(b=i,y=Date.now(),Y()),q()}function si(e){let t=ri(e);t&&(b=J(_),y=Date.now(),Y(),ni(t),ai())}function ci(e){let t=e&&typeof e==`object`?e:null,n=t?.run&&typeof t.run==`object`?t.run:null,r=typeof t?.id==`string`?t.id:typeof n?.id==`string`?n.id:``;if(!r)return;_=_.filter(e=>e.id!==r),b=J(_),y=Date.now(),Y();let i=document.querySelector(`[data-run-row-id="${CSS.escape(r)}"]`);i&&i.remove(),ai(),U(),W(),G()}function li(){if(C!==null&&(window.clearInterval(C),C=null),w!==null&&(window.clearTimeout(w),w=null),S){let e=S;S=null,e.onopen=null,e.onmessage=null,e.onerror=null,e.onclose=null;try{e.close()}catch{}}}function ui(){E&&=(E.close(),null),D!==null&&(window.clearTimeout(D),D=null)}function di(){li(),ui(),Z()}function ea(){if(li(),ui(),!m.live||typeof WebSocket>`u`)ta();else try{let e=window.location.protocol===`https:`?`wss:`:`ws:`,t=new WebSocket(`${e}//${window.location.host}/api/ws`);S=t;let n=!1;t.onopen=()=>{if(S!==t)try{t.close()}catch{}else n=!0,x=`ws`,T=2e3,Z(),X(),C=window.setInterval(()=>{if(S===t&&t.readyState===WebSocket.OPEN)try{t.send(`ping`)}catch{}},25e3)},t.onmessage=e=>{if(S===t&&typeof e.data==`string`)try{let t=JSON.parse(e.data),n=typeof t?.event==`string`?t.event:``,r=t&&`data`in t?t.data:t;if(n===`pong`)return;n===`snapshot`?oi(r):n===`run_started`||n===`run_progress`||n===`run_finished`?si(r):n===`run_removed`&&ci(r)}catch{}},t.onerror=()=>{if(S===t)try{t.close()}catch{}},t.onclose=e=>{if(S===t){if(C!==null&&(window.clearInterval(C),C=null),S=null,!m.live)x=`paused`,X();else if(e.code===1008)ui(),Z(),x=`unauthorized`,X(),_.length===0&&ce(`WebSocket /api/ws closed with code 1008 (unauthorized).`);else if(x=`poll`,X(),ta(),n){let e=T;T=Math.min(3e4,T*2),w=window.setTimeout(()=>{w=null,m.live&&x!==`ws`&&x!==`unauthorized`&&ea()},e)}}}}catch{ta()}}function ta(){if(ui(),!m.live||typeof EventSource>`u`)x=m.live?`poll`:`paused`,X(),m.live&&ii();else try{let e=new EventSource(`/api/events`);E=e,e.addEventListener(`open`,()=>{E!==e||x===`ws`?e.close():(x=`sse`,O=2e3,Z(),X())});let t=t=>{if(E===e)try{oi(JSON.parse(t.data))}catch{}};e.addEventListener(`snapshot`,t),e.addEventListener(`message`,t);let n=t=>{if(E===e)try{si(JSON.parse(t.data))}catch{}};e.addEventListener(`run_started`,n),e.addEventListener(`run_progress`,n),e.addEventListener(`run_finished`,n),e.addEventListener(`run_removed`,t=>{if(E===e)try{ci(JSON.parse(t.data))}catch{}}),e.addEventListener(`heartbeat`,()=>{E===e&&x!==`sse`&&(x=`sse`,X())}),e.addEventListener(`error`,()=>{if(e.close(),E===e&&(E=null),!m.live||x===`ws`)return;x=`poll`,X(),ii();let t=O;O=Math.min(3e4,O*2),D=window.setTimeout(()=>{D=null,m.live&&x!==`ws`&&(Q(),$(!1))},t)})}catch{x=`poll`,X(),ii()}}function Q(){di(),m.live?ea():(x=`paused`,X())}async function na(){try{let e=await fetch(`/api/stats`,{cache:`no-store`});if(!e.ok)return;let t=await e.json();v=o(t,_),U()}catch{}}async function $(e=!1){try{let t=await fetch(`/api/runs`,{cache:`no-store`,headers:oe()});if(t.status===401||t.status===403){di(),x=`unauthorized`,X(),ce(`GET /api/runs returned HTTP ${t.status} (unauthorized).`);return}if(!t.ok)throw Error(`HTTP ${t.status}`);let n=await t.json(),r=s(n),i=J(r),a=i!==b;_=r,(x===`unauthorized`||x===`disconnected`)&&(x=m.live?`poll`:`paused`,X()),(a||e||!y)&&(b=i,y=Date.now(),Y(),q())}catch(e){let n=e instanceof Error?e.message:String(e);x!==`ws`&&x!==`sse`&&(x=`disconnected`,X()),N.innerHTML=`<div class="Box">
          <div class="Box-header d-flex flex-items-center flex-justify-between flex-wrap gap-2">
            <div class="f5 text-bold color-fg-danger">Disconnected</div>
            <span class="ci-status-pill ci-status-pill--danger">Fetch failed</span>
          </div>
          <div class="Box-row p-4">
            <p class="f5 color-fg-danger mb-3">Failed to fetch <code>/api/runs</code>: ${t(n)}</p>
            <button type="button" id="btn-retry-runs" class="btn btn-sm">Retry</button>
          </div>
        </div>`,document.getElementById(`btn-retry-runs`)?.addEventListener(`click`,()=>{$(!0),m.live&&Q()})}finally{m.live&&x!==`ws`&&x!==`sse`&&x!==`unauthorized`&&ii()}}async function ra(){let[e,t]=await Promise.allSettled([fetch(`/api/repos`,{cache:`no-store`}).then(e=>e.ok?e.json():Promise.reject(Error(`HTTP ${e.status}`))),fetch(`/api/targets`,{cache:`no-store`}).then(e=>e.ok?e.json():Promise.reject(Error(`HTTP ${e.status}`)))]);e.status===`fulfilled`&&Array.isArray(e.value?.repos)?(h=e.value.repos,W()):et.innerHTML=`<li class="f6 color-fg-danger px-2 py-1">Failed to load /api/repos</li>`,t.status===`fulfilled`&&t.value?.targets?(g=t.value.targets,G()):it.innerHTML=`<div class="f6 color-fg-danger px-2 py-1">Failed to load /api/targets</div>`}document.addEventListener(`click`,e=>{if(e.defaultPrevented||e.metaKey||e.ctrlKey||e.shiftKey||e.altKey||e.button!==0)return;let t=e.target?.closest(`a`);if(t){if(t.dataset.navReset===`true`)e.preventDefault(),H({repo:``,target:``,status:`all`,sha:``,branch:``,q:``,sort:``,view:`list`});else if(t.dataset.navRepo!==void 0)e.preventDefault(),H({repo:t.dataset.navRepo,sha:``,branch:``});else if(t.dataset.navTarget!==void 0)e.preventDefault(),H({target:t.dataset.navTarget});else if(t.dataset.navSha!==void 0)e.preventDefault(),H({sha:t.dataset.navSha,repo:``,branch:``});else if(t.dataset.navBranch!==void 0)e.preventDefault(),H({branch:t.dataset.navBranch});else if(t.dataset.navStatus!==void 0){e.preventDefault();let n=t.dataset.navStatus;H({status:[`success`,`failure`,`running`,`queued`,`cancelled`].includes(n)?n:`all`})}else if(t.dataset.stateFilter!==void 0)e.preventDefault(),H({status:t.dataset.stateFilter||`all`});else if(t.dataset.viewMode!==void 0)e.preventDefault(),H({view:t.dataset.viewMode===`grouped`?`grouped`:`list`});else if(t.dataset.navSort!==void 0)e.preventDefault(),H({sort:m.sort===`duration`?``:`duration`});else if(t.dataset.clearKey){e.preventDefault();let n=t.dataset.clearKey;n===`repo`?H({repo:``}):n===`target`?H({target:``}):n===`sha`?H({sha:``}):n===`branch`?H({branch:``}):n===`status`?H({status:`all`}):n===`sort`&&H({sort:``})}}}),j.addEventListener(`change`,()=>{H({target:j.value})}),F.addEventListener(`input`,()=>{m={...m,q:F.value},ti();let e=p(m);e!==window.location.pathname+window.location.search&&(z?window.history.replaceState(m,``,e):(z=!0,window.history.pushState(m,``,e))),B!==null&&window.clearTimeout(B),B=window.setTimeout(()=>{z=!1,B=null},2e3)}),F.addEventListener(`blur`,()=>{z=!1}),ut.addEventListener(`click`,()=>{let e=!m.live;H({live:e},!0),e?Q():(di(),x=`paused`,X())}),lt.addEventListener(`click`,()=>{A=5,$(!0),na(),ra()}),window.addEventListener(`popstate`,()=>{let e=m.live;m=ie(),tr(),q(),m.live!==e&&(m.live?Q():(di(),x=`paused`,X()))}),window.setInterval(()=>{Y(),m.live&&x===`poll`&&A>1&&(A--,X());let e=Date.now();document.querySelectorAll(`[data-live-started]`).forEach(t=>{let n=Number(t.dataset.liveStarted);Number.isFinite(n)&&n>0&&(t.textContent=r(Math.max(0,e-n)))})},1e3),tr(),ra(),na(),$(!0),m.live&&Q();