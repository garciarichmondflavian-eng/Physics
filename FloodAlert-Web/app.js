// Flood Alert web app: Start -> phone number -> SMS code (OTP) -> linked + test SMS.
// Talks to the ESP8266 gateway: POST /api/otp/send, /api/otp/verify, /api/test
(() => {
  const $ = (id) => document.getElementById(id);
  const S = { base: localStorage.getItem("fa.base") || "http://floodalert.local", demo: localStorage.getItem("fa.demo") === "1", phone: "", demoCode: "", cd: 0 };
  const ERR = {
    bad: "That doesn't look like a Philippine mobile number. Use 09XXXXXXXXX.",
    wait: "Please wait a few seconds before asking for another code.",
    send: "The SMS could not be sent. Check Wi-Fi, SMS credits and the API token.",
    nootp: "Request a new code first.",
    expired: "That code expired or had too many tries. Request a new one.",
    wrong: "That code isn't right. Check the text and try again.",
    full: "This device already has 3 numbers linked.",
    nonum: "Link your number first.",
  };

  function show(v) {
    document.querySelectorAll("[data-view]").forEach((e) => { if (e !== document.body) e.hidden = e.dataset.view !== v; });
    document.body.dataset.view = v;
    if (v === "home") loop(); else stop();
    scrollTo(0, 0);
  }
  function say(id, text, good) { const m = $(id); m.textContent = text; m.className = "msg " + (good ? "ok" : "bad"); }
  function toast(t) { const e = $("toast"); e.textContent = t; e.hidden = false; clearTimeout(toast.t); toast.t = setTimeout(() => (e.hidden = true), 9000); }

  function normalize(raw) {
    let d = raw.replace(/\D/g, "");
    if (d.length === 12 && d.startsWith("639")) d = "0" + d.slice(2);
    return d.length === 11 && d.startsWith("09") ? d : "";
  }

  async function api(path, body) {
    if (S.demo) return demo(path, body);
    const ctl = new AbortController(), t = setTimeout(() => ctl.abort(), 45000);
    try {
      const base = /^https?:\/\//i.test(S.base) ? S.base : "http://" + S.base;
      const r = await fetch(base.replace(/\/+$/, "") + path, { method: "POST", headers: { "Content-Type": "application/x-www-form-urlencoded" }, body: new URLSearchParams(body), signal: ctl.signal });
      return await r.json();
    } finally { clearTimeout(t); }
  }
  async function demo(path, b) {
    await new Promise((r) => setTimeout(r, 700));
    if (path.endsWith("/send")) { S.demoCode = String(100000 + ((Math.random() * 900000) | 0)); toast("Demo code: " + S.demoCode); return { ok: true }; }
    if (path.endsWith("/verify")) return b.code === S.demoCode ? { ok: true } : { ok: false, error: "wrong" };
    return { ok: true };
  }

  // Runs fn with the button disabled; maps errors to messages.
  async function run(btn, busyText, msgId, fn) {
    const old = btn.textContent; btn.disabled = true; btn.textContent = busyText;
    try { const r = await fn(); if (!r.ok) say(msgId, ERR[r.error] || "Something went wrong.", false); return r; }
    catch (e) { say(msgId, "Can't reach the device. Check the address (menu at bottom right) and that you're on the same Wi-Fi.", false); return { ok: false }; }
    finally { btn.disabled = false; btn.textContent = old; }
  }

  function countdown() {
    clearInterval(S.cd); let n = 30; const b = $("resend"); b.disabled = true;
    S.cd = setInterval(() => { n--; b.textContent = n > 0 ? "Resend code (" + n + "s)" : "Resend code"; if (n <= 0) { clearInterval(S.cd); b.disabled = false; } }, 1000);
    b.textContent = "Resend code (30s)";
  }
  async function sendCode(btn) {
    const r = await run(btn, "Sending...", "msg-phone", () => api("/api/otp/send", { phone: S.phone }));
    if (r.ok) { $("f-phone").hidden = true; $("f-otp").hidden = false; $("sent-to").textContent = S.phone; say("msg-phone", "", true); countdown(); $("otp").focus(); }
  }

  $("start").onclick = () => { show("phone"); $("phone").focus(); };
  $("f-phone").onsubmit = (e) => {
    e.preventDefault();
    S.phone = normalize($("phone").value);
    if (!S.phone) return say("msg-phone", ERR.bad, false);
    sendCode(e.submitter || e.target.querySelector("button"));
  };
  $("resend").onclick = (e) => sendCode(e.target);
  $("change").onclick = () => { clearInterval(S.cd); $("f-otp").hidden = true; $("f-phone").hidden = false; $("otp").value = ""; say("msg-phone", "", true); };
  $("f-otp").onsubmit = async (e) => {
    e.preventDefault();
    const code = $("otp").value.trim();
    if (!/^\d{6}$/.test(code)) return say("msg-phone", "Enter the 6-digit code.", false);
    const r = await run(e.submitter, "Verifying...", "msg-phone", () => api("/api/otp/verify", { phone: S.phone, code }));
    if (r.ok) { clearInterval(S.cd); $("linked-num").textContent = S.phone; say("msg-done", "", true); show("done"); }
  };
  $("test").onclick = async (e) => {
    const r = await run(e.target, "Sending...", "msg-done", () => api("/api/test", { phone: S.phone }));
    if (r.ok) say("msg-done", "Test SMS sent. Check your phone in a few seconds.", true);
  };

  document.querySelectorAll("[data-go]").forEach((a) => a.onclick = (e) => {
    e.preventDefault(); const g = a.dataset.go; show("home");
    if (g !== "home") requestAnimationFrame(() => $(g).scrollIntoView({ behavior: "smooth" }));
  });

  // Device settings
  $("addr").value = S.base.replace(/^https?:\/\//, ""); $("demo").checked = S.demo;
  $("dev-open").onclick = () => $("dev").showModal();
  $("f-dev").onsubmit = (e) => {
    if (e.submitter && e.submitter.value === "save") {
      S.base = $("addr").value.trim() || "floodalert.local"; S.demo = $("demo").checked;
      localStorage.setItem("fa.base", S.base); localStorage.setItem("fa.demo", S.demo ? "1" : "0");
    }
  };

  // Landing background: optional photo (assets/hero.jpg) + falling rain
  const img = new Image(); img.onload = () => document.querySelector(".photo").classList.add("on");
  document.documentElement.style.setProperty("--photo", "url(assets/hero.jpg)"); img.src = "assets/hero.jpg";

  const cv = $("rain"), cx = cv.getContext("2d"); let drops = [], raf = 0;
  const reduce = matchMedia("(prefers-reduced-motion: reduce)").matches;
  function size() { cv.width = cv.clientWidth; cv.height = cv.clientHeight; drops = Array.from({ length: Math.min(180, cv.width / 8) }, () => ({ x: Math.random() * cv.width, y: Math.random() * cv.height, l: 10 + Math.random() * 18, v: 9 + Math.random() * 9 })); }
  function frame() {
    cx.clearRect(0, 0, cv.width, cv.height); cx.strokeStyle = "rgba(234,248,255,.55)"; cx.lineWidth = 1.2; cx.beginPath();
    for (const d of drops) { cx.moveTo(d.x, d.y); cx.lineTo(d.x - d.l * .15, d.y + d.l); d.y += d.v; d.x -= d.v * .15; if (d.y > cv.height) { d.y = -d.l; d.x = Math.random() * cv.width * 1.1; } }
    cx.stroke(); raf = requestAnimationFrame(frame);
  }
  function loop() { cancelAnimationFrame(raf); size(); if (reduce) { frame(); cancelAnimationFrame(raf); } else frame(); }
  function stop() { cancelAnimationFrame(raf); }
  addEventListener("resize", () => { if (document.body.dataset.view === "home") size(); });
  loop();
})();
