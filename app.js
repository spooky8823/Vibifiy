const OWNER="spooky8823",REPO="Vibifiy",API="https://api.github.com/repos/"+OWNER+"/"+REPO;
const projects=[
{id:"vibipass",name:"VibiPass",summary:"A privacy-first password and secure information manager designed around local encryption and ownership of your data.",status:"Released · v1.0.97",repo:"VibiPass",readme:"site-content/vibipass-readme.txt",icon:"VibiPass/assets/vibipass.png",kind:"Password manager"},
{id:"vibrium",name:"Vibrium",summary:"A desktop web browser with customizable browsing, privacy controls, ad blocking and isolated browsing features.",status:"Active development",repo:"Vibrium",readme:"site-content/vibrium-readme.txt",icon:"Vibrium/icons/appicon.png",kind:"Desktop browser"},
{id:"vibiclaw",name:"VibiClaw",summary:"A desktop AI coding assistant built around developer control, transparent workflows and permission-aware project access.",status:"Development paused",repo:"VibiClaw",readme:"site-content/vibiclaw-readme.txt",icon:null,kind:"AI coding assistant"}
];
let releases=[],current=null,feedbackTab="reviews",rating=0,client=null;
const $=s=>document.querySelector(s),esc=s=>String(s??"").replace(/[&<>"']/g,c=>({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]));
const raw=path=>"https://raw.githubusercontent.com/"+OWNER+"/"+REPO+"/main/"+path;
const voter=()=>{let id=localStorage.getItem("vibifiy-voter");if(!id){id=crypto.randomUUID();localStorage.setItem("vibifiy-voter",id)}return id};
function supabase(){const c=window.VIBIFIY_STORE_CONFIG||{};if(!c.supabaseUrl||!c.supabaseAnonKey)return null;if(window.supabase)return window.supabase.createClient(c.supabaseUrl,c.supabaseAnonKey);if(!window.__vibifiySupabaseLoading){window.__vibifiySupabaseLoading=true;const script=document.createElement("script");script.src="https://cdn.jsdelivr.net/npm/@supabase/supabase-js@2";script.async=true;script.onload=()=>{window.__vibifiySupabaseLoading=false;if(window.supabase){client=window.supabase.createClient(c.supabaseUrl,c.supabaseAnonKey);if(current)renderFeedback()}};script.onerror=()=>{window.__vibifiySupabaseLoading=false};document.head.appendChild(script)}return null}
function safeReadmeUrl(value){
  const raw=String(value||"").trim();
  if(!raw)return "";
  if(/^(\.\/|\/|#)/.test(raw))return raw;
  try{const u=new URL(raw,location.href);return ["https:","http:","mailto:"].includes(u.protocol)?u.href:""}catch(e){return ""}
}
function sanitizeReadmeHtml(source){
  const parsed=new DOMParser().parseFromString(String(source),"text/html");
  const allowed=new Set(["p","div","span","img","a","br","hr","h1","h2","h3","h4","strong","b","em","i","ul","ol","li","blockquote","pre","code","table","thead","tbody","tr","th","td"]);
  const voidTags=new Set(["img","br","hr"]);
  function walk(node){
    if(node.nodeType===3)return esc(node.nodeValue||"");
    if(node.nodeType!==1)return "";
    const tag=node.tagName.toLowerCase();
    if(["script","style","iframe","object","embed","svg","math","form","input","video","audio"].includes(tag))return "";
    const children=Array.from(node.childNodes).map(walk).join("");
    if(!allowed.has(tag))return children;
    const attrs=[];
    if(tag==="img"){
      const src=safeReadmeUrl(node.getAttribute("src"));
      if(!src)return "";
      attrs.push('src="'+esc(src)+'"');
      for(const key of ["alt","width","height"]){const v=node.getAttribute(key);if(v&&(/^(alt)$/.test(key)||/^\d{1,4}$/.test(v)))attrs.push(key+'="'+esc(v)+'"')}
      attrs.push('loading="lazy"');
      const align=node.getAttribute("align");if(align&&["left","right","center"].includes(align.toLowerCase()))attrs.push('align="'+align.toLowerCase()+'"');
    }else if(tag==="a"){
      const href=safeReadmeUrl(node.getAttribute("href"));
      if(!href)return children;
      attrs.push('href="'+esc(href)+'"','target="_blank"','rel="noopener noreferrer"');
    }else if(["p","div","h1","h2","h3","h4","th","td"].includes(tag)){
      const align=node.getAttribute("align");if(align&&["left","right","center"].includes(align.toLowerCase()))attrs.push('align="'+align.toLowerCase()+'"');
    }
    return "<"+tag+(attrs.length?" "+attrs.join(" "):"")+(voidTags.has(tag)?">":">"+children+"</"+tag+">");
  }
  return Array.from(parsed.body.childNodes).map(walk).join("");
}
function renderMarkdown(source){
  const lines=String(source).replace(/\r/g,"").split("\n");
  let html="",paragraph=[],list=false,rawBlock=[];
  const endList=()=>{if(list){html+="</ul>";list=false}};
  const flushParagraph=()=>{if(paragraph.length){html+="<p>"+inlineReadme(paragraph.join(" "))+"</p>";paragraph=[]}};
  const flushRaw=()=>{if(rawBlock.length){html+=sanitizeReadmeHtml(rawBlock.join("\n"));rawBlock=[]}};
  for(const original of lines){
    const line=original.trimEnd(),trimmed=line.trim();
    if(rawBlock.length){
      if(!trimmed){flushRaw();continue}
      rawBlock.push(line);continue;
    }
    if(!trimmed){flushParagraph();endList();continue}
    if(/^<(p|div|img|a|h[1-6]|table|thead|tbody|tr|th|td|ul|ol|li|blockquote|hr|br)\b/i.test(trimmed)){
      flushParagraph();endList();rawBlock.push(line);continue;
    }
    const heading=trimmed.match(/^(#{1,6})\s+(.+)$/);
    if(heading){flushParagraph();endList();const level=heading[1].length;html+="<h"+level+">"+inlineReadme(heading[2])+"</h"+level+">";continue}
    if(/^---+\s*$/.test(trimmed)||/^\*\*\*+\s*$/.test(trimmed)){flushParagraph();endList();html+="<hr>";continue}
    if(/^[-*]\s+/.test(trimmed)){flushParagraph();if(!list){html+="<ul>";list=true}html+="<li>"+inlineReadme(trimmed.replace(/^[-*]\s+/,""))+"</li>";continue}
    if(/^>\s?/.test(trimmed)){flushParagraph();endList();html+="<blockquote>"+inlineReadme(trimmed.replace(/^>\s?/,""))+"</blockquote>";continue}
    endList();paragraph.push(trimmed);
  }
  flushRaw();flushParagraph();endList();return html;
}
function inlineReadme(source){
  const fragments=[];
  let text=String(source).replace(/<img\b[^>]*\/?>/gi,tag=>{const token="READMEHTML"+fragments.length+"TOKEN";fragments.push(sanitizeReadmeHtml(tag));return token});
  text=text.replace(/\[!\[([^\]]*)\]\((https?:\/\/[^)\s]+)\)\]\(([^)\s]+)\)/g,(match,alt,imageUrl,linkUrl)=>{
    const image=safeReadmeUrl(imageUrl);
    let href=safeReadmeUrl(linkUrl);
    if(/^\.\.?\//.test(linkUrl)){try{href=new URL(linkUrl,"https://github.com/"+OWNER+"/"+REPO+"/tree/main/").href}catch(e){href=""}}
    if(!image||!href)return alt;
    const token="READMEBADGE"+fragments.length+"TOKEN";
    const icon=/icon=github/i.test(imageUrl)?'<svg viewBox="0 0 24 24" aria-hidden="true"><path fill="currentColor" d="M12 .8a11.2 11.2 0 0 0-3.54 21.83c.56.1.76-.24.76-.54v-2.1c-3.1.67-3.76-1.32-3.76-1.32-.51-1.3-1.24-1.65-1.24-1.65-1.02-.7.08-.69.08-.69 1.13.08 1.72 1.16 1.72 1.16 1 .1.75 2.02 3.18 1.54.1-.73.39-1.22.7-1.5-2.48-.28-5.08-1.24-5.08-5.52 0-1.22.44-2.22 1.16-3-.12-.28-.5-1.42.11-2.96 0 0 .95-.3 3.08 1.15a10.7 10.7 0 0 1 5.6 0c2.14-1.45 3.08-1.15 3.08-1.15.62 1.54.23 2.68.12 2.96.72.78 1.15 1.78 1.15 3.0 0 4.29-2.6 5.23-5.09 5.51.4.35.75 1.02.75 2.06v3.05c0 .3.2.65.77.54A11.2 11.2 0 0 0 12 .8Z"/></svg>':/icon=mail/i.test(imageUrl)?'<span aria-hidden="true">✉</span>':'<span aria-hidden="true">↗</span>';
    fragments.push('<a class="readme-source-badge" href="'+esc(href)+'" target="_blank" rel="noopener noreferrer">'+icon+'<span>'+esc(alt)+'</span></a>');
    return token;
  });
  text=esc(text);
  text=text.replace(/!\[([^\]]*)\]\((https?:\/\/[^)\s]+)\)/g,(m,alt,url)=>'<img src="'+esc(url)+'" alt="'+esc(alt)+'" loading="lazy">');
  text=text.replace(/\[([^\]]+)\]\(([^)\s]+)\)/g,(m,label,url)=>{let href=safeReadmeUrl(url);if(!href)return label;if(/^\.\.?\//.test(url)){try{href=new URL(url,"https://github.com/"+OWNER+"/"+REPO+"/tree/main/").href}catch(e){return label}}return '<a href="'+esc(href)+'" target="_blank" rel="noopener noreferrer">'+label+'</a>'});
  text=text.replace(/\x60([^\x60]+)\x60/g,"<code>$1</code>").replace(/\*\*(.*?)\*\*/g,"<strong>$1</strong>").replace(/\*([^*]+)\*/g,"<em>$1</em>");
  fragments.forEach((fragment,index)=>{text=text.replace("READMEHTML"+index+"TOKEN",fragment).replace("READMEBADGE"+index+"TOKEN",fragment)});
  return text;
}
function releaseFor(id){if(id==="vibrium")return releases.find(r=>r.tag_name==="vibrium-latest");if(id==="vibipass")return releases.find(r=>r.tag_name==="v1.0.97"||r.name?.startsWith("VibiPass"));return null}
function iconMarkup(p){return p.icon?'<img class="app-icon" src="'+raw(p.icon)+'" alt="'+esc(p.name)+' icon">':'<div class="app-icon app-icon-fallback" aria-label="VibiClaw icon placeholder">🦾</div>'}
function card(p){const r=releaseFor(p.id),available=!!(r?.assets?.some(a=>!/(sha256|BUILD_INFO)/i.test(a.name)));return '<article class="app-card" data-app="'+p.id+'" tabindex="0" role="button" aria-label="View '+p.name+'"><div class="card-top">'+iconMarkup(p)+'<span class="card-status '+(available?"available":"")+'">'+esc(p.status)+'</span></div><h3 class="card-title">'+p.name+'</h3><p class="card-desc">'+esc(p.summary)+'</p><div class="card-bottom"><span>'+esc(p.kind.toUpperCase())+'</span><strong>EXPLORE APP <span class="card-arrow">↗</span></strong></div></article>'}
function renderCards(filter=""){if(!$("#appList"))return;const list=projects.filter(p=>(p.name+" "+p.summary+" "+p.kind).toLowerCase().includes(filter.toLowerCase()));$("#appList").innerHTML=list.map(card).join("")||'<p class="empty-state">No applications match that search.</p>';if($("#catalogStatus"))$("#catalogStatus").textContent="";document.querySelectorAll(".app-card[data-app]").forEach(el=>{el.addEventListener("click",()=>openApp(el.dataset.app));el.addEventListener("keydown",e=>{if(e.key==="Enter"||e.key===" "){e.preventDefault();openApp(el.dataset.app)}})})}
async function loadReleases(){try{const res=await fetch(API+"/releases?per_page=30");if(!res.ok)throw Error("GitHub releases unavailable");releases=await res.json()}catch(e){const status=$("#catalogStatus");if(status)status.textContent="Release information is temporarily unavailable. Source links remain available."; }}
function detectedPlatform(){const p=(navigator.userAgentData?.platform||navigator.platform||navigator.userAgent||"").toLowerCase();if(p.includes("win"))return "windows";if(p.includes("linux")||p.includes("x11"))return "linux";if(p.includes("mac")||p.includes("darwin"))return "macos";return null}
function assetPlatform(name){const n=name.toLowerCase();if(/windows|win32|win64|\.msi|\.exe|\.msix|\.appx/.test(n))return "windows";if(/linux|\.deb|\.rpm|\.appimage|\.flatpak/.test(n))return "linux";if(/macos|mac-os|darwin|\.dmg|\.pkg/.test(n))return "macos";return "other"}
function platformIcon(os){
  const files={windows:"windows.png",linux:"linux.png",macos:"macos.png"};
  const labels={windows:"Windows",linux:"Linux",macos:"macOS"};
  return '<img src="'+raw(files[os])+'" alt="" aria-hidden="true">';
}
function distroIcon(distro){
  const files={debian:"debian.png",fedora:"fedora.png",arch:"arch.png"};
  return '<img src="'+raw(files[distro])+'" alt="" aria-hidden="true">';
}
function downloads(p,selected=detectedPlatform(),distro="debian"){
  const config={
    windows:{label:"Windows",extension:/\\.exe$/i},
    macos:{label:"macOS",extension:/\\.dmg$/i},
    linux:{label:"Linux",extension:null}
  };
  const distros={
    debian:{label:"Debian",extension:/\\.deb$/i},
    fedora:{label:"Fedora",extension:/\\.rpm$/i},
    arch:{label:"Arch Linux",extension:/\\.(pkg\\.tar\\.zst|tar\\.zst)$/i}
  };
  const release=releaseFor(p.id),assets=(release?.assets||[]).filter(a=>!/(sha256|BUILD_INFO)/i.test(a.name));
  const target=config[selected];
  const chosen=selected==="linux"?distros[distro]:target;
  const asset=chosen?.extension?assets.find(a=>chosen.extension.test(a.name)):null;
  const choices=["windows","linux","macos"].map(key=>[key,config[key]]).map(([key,os])=>'<button class="platform-choice platform-'+key+' '+(selected===key?'selected':'')+'" type="button" data-platform="'+key+'" aria-pressed="'+(selected===key)+'">'+platformIcon(key)+'<span>'+os.label+'</span></button>').join("");
  const distroChoices=selected==="linux"?'<div class="distro-picker" aria-label="Choose Linux distribution">'+Object.entries(distros).map(([key,item])=>'<button class="distro-choice distro-'+key+' '+(distro===key?'selected':'')+'" type="button" data-distro="'+key+'" aria-pressed="'+(distro===key)+'">'+distroIcon(key)+'<span>'+item.label+'</span></button>').join("")+'</div>':"";
  const action=asset?'<a class="primary-button download-trigger" href="'+esc(asset.browser_download_url)+'" download="'+esc(asset.name)+'" aria-label="Download '+esc(p.name)+' for '+chosen.label+'">Download <span aria-hidden="true">↓</span></a>':'<button class="primary-button download-trigger" type="button" disabled>Download</button>';
  const message=!selected?"Choose your operating system to continue.":asset?"Ready for "+chosen.label+" · "+asset.name:"No "+(chosen?.label||target?.label||"matching")+" installer is currently published for "+(selected==="linux"?chosen.label:target.label)+".";
  return '<div class="download-menu"><div class="platform-picker" aria-label="Choose operating system">'+choices+'</div>'+distroChoices+action+'<p class="download-empty">'+message+'</p><a class="secondary-button source-view-button" href="sourceview.html?app='+encodeURIComponent(p.id)+'">View Source <span aria-hidden="true">↗</span></a></div>';
}
async function readme(p){try{const controller=new AbortController();const timer=setTimeout(()=>controller.abort(),10000);const res=await fetch("./"+p.readme,{cache:"no-cache",signal:controller.signal});clearTimeout(timer);if(!res.ok)throw Error("HTTP "+res.status);const md=await res.text();return renderMarkdown(md)}catch(e){return '<p class="empty-state">The app documentation could not be loaded. <a href="https://github.com/'+OWNER+'/'+REPO+'/blob/main/'+p.repo+'/README.md" target="_blank" rel="noreferrer">Open the README on GitHub ↗</a></p>'}}
async function openApp(id,fromHistory=false){const p=projects.find(x=>x.id===id);if(!p)return;current=p;if(!fromHistory)history.pushState(null,"","?app="+id);$("#pageStage").hidden=true;$("#appPage").hidden=false;$("#appsNav").classList.add("active");requestAnimationFrame(updateNavPill);document.body.style.overflow="";$("#detailContent").innerHTML='<div class="product-hero"><div class="product-identity">'+iconMarkup(p)+'<div><div class="eyebrow muted">'+esc(p.kind.toUpperCase())+'</div><h1>'+p.name+'</h1><p>'+esc(p.summary)+'</p><div class="product-meta"><span>'+esc(p.status)+'</span><span>Open source</span></div></div></div><div class="detail-actions" id="downloadControls">'+downloads(p)+'</div></div><section class="readme-section"><div class="eyebrow muted">ABOUT THIS APP</div><h2>About '+p.name+'</h2><article class="readme" id="readmeContent"><p class="empty-state">Loading project documentation…</p></article></section><section class="feedback" id="feedback"><div class="eyebrow muted">COMMUNITY</div><h2>Reviews and feedback</h2><div class="feedback-tabs"><button class="feedback-tab active" data-tab="reviews">Reviews</button><button class="feedback-tab" data-tab="bugs">Bug Reports</button></div><div id="feedbackContent"></div></section><section class="related-apps"><div class="eyebrow muted">KEEP EXPLORING</div><h2>More from Vibifiy</h2><div class="app-list related-list" id="relatedApps"></div></section>';const downloadControls=$("#downloadControls");let selectedPlatform=detectedPlatform(),selectedDistro="debian";downloadControls.addEventListener("click",event=>{const choice=event.target.closest("[data-platform],[data-distro]");if(!choice)return;if(choice.dataset.platform){selectedPlatform=choice.dataset.platform;if(selectedPlatform==="linux")selectedDistro="debian"}if(choice.dataset.distro)selectedDistro=choice.dataset.distro;downloadControls.innerHTML=downloads(p,selectedPlatform,selectedDistro)});$("#readmeContent").innerHTML=await readme(p);if(current?.id!==id)return;$("#detailContent").querySelectorAll("[data-tab]").forEach(b=>b.addEventListener("click",()=>setFeedbackTab(b.dataset.tab)));setFeedbackTab("reviews");const related=projects.filter(x=>x.id!==id);$("#relatedApps").innerHTML=related.map(card).join("");$("#relatedApps").querySelectorAll("[data-app]").forEach(el=>{el.addEventListener("click",()=>openApp(el.dataset.app));el.addEventListener("keydown",e=>{if(e.key==="Enter"||e.key===" "){e.preventDefault();openApp(el.dataset.app)}})});window.scrollTo({top:0,behavior:"instant"})}
function updateNavPill(){const nav=$(".main-nav"),active=nav?.querySelector(".nav-link.active");if(!nav||!active)return;nav.style.setProperty("--nav-pill-x",active.offsetLeft+"px");nav.style.setProperty("--nav-pill-width",active.offsetWidth+"px")}
function setPage(page,updateHistory=true){current=null;const stage=$("#pageStage");if(stage){stage.classList.toggle("apps-active",page==="apps");stage.hidden=false}if($("#appPage"))$("#appPage").hidden=true;if($("#homePage"))$("#homePage").classList.toggle("active",page==="home");if($("#appsPage"))$("#appsPage").classList.toggle("active",page==="apps");if($("#appsNav"))$("#appsNav").classList.toggle("active",page==="apps");if($("#homePageNav"))$("#homePageNav").classList.toggle("active",page==="home");requestAnimationFrame(updateNavPill);document.body.style.overflow="";if(updateHistory)history.pushState(null,"",page==="apps"?"apps.html":"index.html");window.scrollTo({top:0,behavior:"instant"})}
function closeApp(){window.location.href="apps.html"}
function showAppsPage(){window.location.href="apps.html"}
function showHomePage(){window.location.href="index.html"}
function setFeedbackTab(tab){feedbackTab=tab;rating=0;$("#detailContent").querySelectorAll("[data-tab]").forEach(b=>b.classList.toggle("active",b.dataset.tab===tab));renderFeedback()}
function backendReady(){return !!client}
function feedbackNotice(){return backendReady()?"":"<p class='empty-state'>Community posting is not connected yet. The store owner needs to add the Supabase publishable key and run the setup SQL. Browsing and downloads work without it.</p>"}
function formMarkup(){const review=feedbackTab==="reviews";return '<form class="feedback-form" id="feedbackForm"><h3>'+(review?"Write a review":"Report a bug")+'</h3><label class="field"><span>DISPLAY NAME</span><input name="name" maxlength="60" required placeholder="Your name"></label>'+(review?'<div class="field"><span>YOUR RATING</span><div class="stars" id="starPicker">'+[1,2,3,4,5].map(n=>'<button type="button" class="star" data-star="'+n+'" aria-label="'+n+' stars">★</button>').join("")+'</div></div>':'<label class="field"><span>SHORT TITLE</span><input name="title" maxlength="120" required placeholder="What went wrong?"></label>')+'<label class="field"><span>'+(review?"YOUR REVIEW":"BUG DETAILS")+'</span><textarea name="body" maxlength="'+(review?2000:3000)+'" required placeholder="'+(review?"Share your experience…":"Steps to reproduce, expected result and what happened…")+'"></textarea></label><label class="field"><span>IMAGE (OPTIONAL, PNG/JPG/WEBP, MAX 5 MB)</span><input type="file" name="image" accept="image/png,image/jpeg,image/webp"></label><button class="submit-button" type="submit">'+(review?"POST REVIEW":"SUBMIT BUG REPORT")+'</button><span class="form-message" id="formMessage"></span></form>'}
async function renderFeedback(){const host=$("#feedbackContent");if(!host)return;host.innerHTML=feedbackNotice()+formMarkup()+'<div class="feedback-list" id="feedbackList"><p class="empty-state">Loading community posts…</p></div>';const stars=$("#starPicker");if(stars)stars.addEventListener("click",e=>{const b=e.target.closest("[data-star]");if(!b)return;rating=Number(b.dataset.star);stars.querySelectorAll(".star").forEach(x=>x.classList.toggle("selected",Number(x.dataset.star)<=rating))});$("#feedbackForm").addEventListener("submit",submitFeedback);await loadFeedback()}
async function loadFeedback(){const list=$("#feedbackList");if(!list||!current)return;if(!client){list.innerHTML='<p class="empty-state">Reviews and bug reports will appear here once community storage is configured.</p>';return}const table=feedbackTab==="reviews"?"app_store_reviews":"app_store_bugs";const {data,error}=await client.from(table).select("*").eq("app_id",current.id).order("created_at",{ascending:false}).limit(50);if(error){list.innerHTML='<p class="empty-state">Could not load posts: '+esc(error.message)+'</p>';return}if(!data?.length){list.innerHTML='<p class="empty-state">Nothing posted yet. You can start the conversation.</p>';return}list.innerHTML=data.map(item=>'<article class="feedback-item"><div class="feedback-item-top"><span>'+esc(item.name)+'</span><span>'+new Date(item.created_at).toLocaleDateString()+'</span></div>'+(feedbackTab==="reviews"?'<div class="stars">'+("★".repeat(item.rating))+'<span style="color:#c5bfb4">'+("★".repeat(5-item.rating))+'</span></div>':'<h4>'+esc(item.title)+'</h4>')+'<p>'+esc(item.body)+'</p>'+(item.image_url?'<img src="'+esc(item.image_url)+'" alt="User attachment">':'')+'<button data-vote="'+item.id+'">'+(feedbackTab==="reviews"?"♥ Like · "+item.likes:"↑ Up vote · "+item.votes)+'</button></article>').join("");list.querySelectorAll("[data-vote]").forEach(b=>b.addEventListener("click",()=>vote(b.dataset.vote,b)))}
async function submitFeedback(e){e.preventDefault();const msg=$("#formMessage"),button=e.submitter,form=e.currentTarget;if(!client){msg.textContent="Community storage is not configured yet.";return}const data=new FormData(form),name=String(data.get("name")||"").trim(),body=String(data.get("body")||"").trim(),file=data.get("image");if(!name||!body||(feedbackTab==="reviews"&&!rating)){msg.textContent=feedbackTab==="reviews"?"Add a name, review and star rating.":"Complete the required fields.";return}button.disabled=true;msg.textContent="Posting…";let image_url=null;try{if(file&&file.size){if(file.size>5*1024*1024)throw Error("Images must be 5 MB or smaller.");const ext=file.type==="image/png"?"png":file.type==="image/webp"?"webp":"jpg",path=current.id+"/"+crypto.randomUUID()+"."+ext;const up=await client.storage.from("app-feedback-images").upload(path,file,{contentType:file.type,upsert:false});if(up.error)throw up.error;image_url=client.storage.from("app-feedback-images").getPublicUrl(path).data.publicUrl}const review=feedbackTab==="reviews",row={app_id:current.id,name,body,image_url};if(review)row.rating=rating;else row.title=String(data.get("title")||"").trim();const result=await client.from(review?"app_store_reviews":"app_store_bugs").insert(row);if(result.error)throw result.error;form.reset();rating=0;msg.textContent="Posted. Thanks for contributing.";await loadFeedback()}catch(err){msg.textContent="Could not post: "+(err.message||"Please try again.")}finally{button.disabled=false}}
async function vote(id,button){if(!client)return;button.disabled=true;const review=feedbackTab==="reviews",table=review?"app_store_review_votes":"app_store_bug_votes",key=review?"review_id":"bug_id";const {error}=await client.from(table).insert({[key]:Number(id),voter_id:voter()});if(error){button.disabled=false;button.textContent=error.code==="23505"?"Already voted":"Vote failed · retry";return}await loadFeedback()}
$("#homePageNav").addEventListener("click",e=>{e.preventDefault();showHomePage()});
$("#appsNav").addEventListener("click",e=>{e.preventDefault();showAppsPage()});
$("#homeNav").addEventListener("click",e=>{e.preventDefault();showHomePage()});
$("#backToApps").addEventListener("click",e=>{e.preventDefault();closeApp()});

$("#mobileMenu").addEventListener("click",()=>document.querySelector(".main-nav").classList.toggle("menu-open"));
window.addEventListener("keydown",e=>{if(e.key==="Escape"&&!$("#appOverlay").hidden)closeApp()});
window.addEventListener("popstate",()=>{const id=new URLSearchParams(location.search).get("app");if(id)openApp(id,true);else if(location.pathname.endsWith("/apps.html"))setPage("apps",false);else setPage("home",false)});
async function loadRepositoryReadme(){const target=$("#repositoryReadmeContent");if(!target)return;target.innerHTML='<p class="catalog-foot">Loading the repository README…</p>';try{const controller=new AbortController();const timer=setTimeout(()=>controller.abort(),10000);const response=await fetch("./site-content/repository-readme.txt",{cache:"no-cache",signal:controller.signal});clearTimeout(timer);if(!response.ok)throw new Error("HTTP "+response.status);const markdown=await response.text();target.innerHTML=renderMarkdown(markdown)}catch(error){target.innerHTML='<p class="empty-state">The repository README could not be loaded. <a href="https://github.com/'+OWNER+'/'+REPO+'/blob/main/README.md" target="_blank" rel="noreferrer">Read it on GitHub ↗</a></p>'}}
loadRepositoryReadme();
(async()=>{client=supabase();renderCards();const id=new URLSearchParams(location.search).get("app");if(id)openApp(id,true);else if($("#appsPage"))setPage("apps",false);else if($("#homePage"))setPage("home",false);loadReleases().then(()=>{renderCards($("#searchInput")?.value||"");if(current){const menu=$("#detailContent .download-menu");if(menu)menu.outerHTML=downloads(current)}}).catch(()=>{});})();


/* Downloads are direct links to the detected operating system installer. */
function applyTheme(theme){const dark=theme==="dark";document.documentElement.dataset.theme=dark?"dark":"light";const button=$("#themeToggle");if(button){button.setAttribute("aria-label",dark?"Switch to light mode":"Switch to dark mode");button.title=dark?"Switch to light mode":"Switch to dark mode";button.querySelector(".theme-label").textContent=dark?"Light":"Dark";button.querySelector(".theme-symbol").textContent=dark?"☼":"◐"}const meta=document.querySelector('meta[name="theme-color"]');if(meta)meta.content=dark?"#141318":"#f5f3ef"}
const savedTheme=localStorage.getItem("vibifiy-theme");applyTheme(savedTheme==="light"?"light":"dark");
$("#themeToggle").addEventListener("click",()=>{const next=document.documentElement.dataset.theme==="dark"?"light":"dark";localStorage.setItem("vibifiy-theme",next);applyTheme(next)});

window.addEventListener("resize",updateNavPill);
