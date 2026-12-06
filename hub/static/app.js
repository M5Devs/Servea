const state = {
  userId: null,
  node: null,
  deal: null,
  checkout: null,
  devMode: false,
};

const $ = (id) => document.getElementById(id);

function escapeHtml(value) {
  return String(value ?? "")
    .replaceAll("&", "&amp;")
    .replaceAll("<", "&lt;")
    .replaceAll(">", "&gt;")
    .replaceAll('"', "&quot;")
    .replaceAll("'", "&#39;");
}

function egp(value) {
  return `${Number(value || 0).toLocaleString("en-EG")} EGP`;
}

function show(id, value) {
  $(id).textContent = typeof value === "string"
    ? value
    : JSON.stringify(value, null, 2);
}

async function api(path, options = {}) {
  const response = await fetch(path, {
    headers: { "Content-Type": "application/json", ...(options.headers || {}) },
    ...options,
  });
  const data = await response.json().catch(() => ({}));
  if (!response.ok || data.ok === false) {
    const message = data?.error?.message || `HTTP ${response.status}`;
    throw new Error(message);
  }
  return data;
}

function requireUser() {
  if (!state.userId) {
    throw new Error("Mock OAuth login first so the hub knows who you are.");
  }
  return state.userId;
}

function renderUser(user) {
  if (!user) {
    $("user-chip").textContent = "Not signed in";
    return;
  }
  const gate = user.eligible
    ? "eligible"
    : `blocked: ${user.eligibility_reason}`;
  $("user-chip").textContent = `user #${user.id} · ${gate}`;
}

async function refreshUser() {
  if (!state.userId) return;
  const data = await api(`/api/auth/me?user_id=${state.userId}`);
  renderUser(data.user);
  show("auth-output", data.user);
}

async function mockLogin() {
  const code = $("login-id").value.trim() || "alice";
  const data = await api("/api/auth/oauth", {
    method: "POST",
    body: JSON.stringify({ provider: "mock", code }),
  });
  state.userId = data.user.id;
  renderUser(data.user);
  show("auth-output", data.user);
}

async function requestPhone() {
  const userId = requireUser();
  const phone = $("phone").value.trim();
  const data = await api("/api/auth/phone/request", {
    method: "POST",
    body: JSON.stringify({ user_id: userId, phone }),
  });
  show("auth-output", {
    message: "Phone code generated. In production this is sent by SMS.",
    code: data.code,
    expires_in: data.expires_in,
  });
}

async function verifyPhone() {
  const userId = requireUser();
  const data = await api("/api/auth/phone/verify", {
    method: "POST",
    body: JSON.stringify({ user_id: userId, code: $("phone-code").value.trim() }),
  });
  renderUser(data.user);
  show("auth-output", data.user);
}

async function setupTotp() {
  const userId = requireUser();
  const data = await api("/api/auth/totp/setup", {
    method: "POST",
    body: JSON.stringify({ user_id: userId }),
  });
  show("auth-output", data);
}

async function confirmTotp() {
  const userId = requireUser();
  const data = await api("/api/auth/totp/confirm", {
    method: "POST",
    body: JSON.stringify({ user_id: userId, code: $("totp-code").value.trim() }),
  });
  renderUser(data.user);
  show("auth-output", data.user);
}

function nodeCard(node) {
  const bench = node.bench || {};
  const cpu = bench.cpu || {};
  const ram = bench.ram || {};
  const disk = bench.disk || {};
  const badgeClass = node.tier === "p2p" ? "p2p" : "do";
  return `
    <article class="node-card">
      <div class="row" style="justify-content:space-between;margin:0">
        <h3>${escapeHtml(cpu.model || `Node #${node.id}`)}</h3>
        <span class="badge ${badgeClass}">${escapeHtml(node.tier_label)}</span>
      </div>
      <div class="price">${egp(node.asking_price_egp)} / month</div>
      <div class="specs">
        <span>${escapeHtml(cpu.logical_cores)} cores · ${Number(cpu.score_mops || 0).toFixed(1)} Mops/s</span>
        <span>${Math.round(Number(ram.total_mb || 0))} MB RAM</span>
        <span>${Number(disk.write_mb_s || 0).toFixed(0)} MB/s write · ${Number(disk.read_mb_s || 0).toFixed(0)} MB/s read</span>
        <span>${escapeHtml(node.relay_subdomain || "relay pending")} · ${escapeHtml(node.status)}</span>
      </div>
      <button class="accent" data-offer="${node.id}">Make an offer</button>
    </article>`;
}

async function loadNodes() {
  const data = await api("/api/nodes");
  const target = $("nodes");
  if (!data.nodes.length) {
    target.innerHTML = '<p class="hint">No online nodes yet. Register one with the API.</p>';
    return;
  }
  target.innerHTML = data.nodes.map(nodeCard).join("");
  target.querySelectorAll("[data-offer]").forEach((button) => {
    button.addEventListener("click", () => makeOffer(Number(button.dataset.offer)));
  });
}

async function makeOffer(nodeId) {
  try {
    const userId = requireUser();
    const node = (await api(`/api/nodes/${nodeId}`)).node;
    const suggested = node.asking_price_egp;
    const price = Number(prompt(`Your offer in EGP (asking ${suggested})`, suggested));
    if (!price || price <= 0) return;
    const data = await api(`/api/nodes/${nodeId}/offers`, {
      method: "POST",
      body: JSON.stringify({
        client_user_id: userId,
        offered_price_egp: price,
      }),
    });
    state.node = node;
    state.deal = data.deal;
    renderDeal();
  } catch (error) {
    alert(error.message);
  }
}

function renderDeal() {
  const deal = state.deal;
  if (!deal) {
    $("deal-body").innerHTML = '<p class="hint">Choose a node and make an offer.</p>';
    ["counter-deal", "accept-deal", "reject-deal"].forEach((id) => { $(id).disabled = true; });
    return;
  }
  const host = Number(state.userId) === Number(deal.node.host_user_id);
  const client = Number(state.userId) === Number(deal.client_user_id);
  $("deal-body").innerHTML = `
    <div class="deal-line"><span>Deal</span><strong>#${deal.id}</strong></div>
    <div class="deal-line"><span>Node</span><strong>#${deal.node_id}</strong></div>
    <div class="deal-line"><span>Status</span><strong class="status">${escapeHtml(deal.status)}</strong></div>
    <div class="deal-line"><span>Current price</span><strong>${egp(deal.offered_price_egp)}</strong></div>
    <div class="deal-line"><span>Escrow</span><strong>${egp(deal.escrow_amount_egp)}</strong></div>
    <div class="deal-line"><span>Claim issued</span><strong>${deal.claim_token_issued ? "yes" : "no"}</strong></div>`;
  $("counter-deal").disabled = !(host && deal.status === "pending");
  $("accept-deal").disabled = !(
    (host && deal.status === "pending") || (client && deal.status === "countered")
  );
  $("reject-deal").disabled = !(
    (host && deal.status === "pending") || (client && deal.status === "countered")
  );
}

async function dealAction(action, body) {
  try {
    const data = await api(`/api/deals/${state.deal.id}/${action}`, {
      method: "POST",
      body: JSON.stringify(body),
    });
    state.deal = data.deal;
    renderDeal();
  } catch (error) {
    alert(error.message);
  }
}

async function counterDeal() {
  const price = Number(prompt("Counter-offer in EGP", state.deal.offered_price_egp));
  if (!price || price <= 0) return;
  await dealAction("counter", {
    host_user_id: state.userId,
    price_egp: price,
  });
}

async function acceptDeal() {
  await dealAction("accept", { user_id: state.userId });
}

async function rejectDeal() {
  await dealAction("reject", { user_id: state.userId });
}

async function createCheckout() {
  try {
    const userId = requireUser();
    if (!state.deal || state.deal.status !== "accepted") {
      throw new Error("The deal must be accepted first.");
    }
    const data = await api(`/api/deals/${state.deal.id}/checkout`, {
      method: "POST",
      body: JSON.stringify({
        client_user_id: userId,
        provider: $("provider").value,
        method: $("method").value,
      }),
    });
    state.checkout = data.checkout;
    show("checkout-output", data.checkout);
    $("mock-pay").hidden = !(
      state.devMode && data.checkout.provider === "mock"
    );
  } catch (error) {
    alert(error.message);
  }
}

async function mockPay() {
  try {
    if (!state.checkout) throw new Error("Create a mock checkout first.");
    const data = await api("/api/dev/pay", {
      method: "POST",
      body: JSON.stringify({ session_id: state.checkout.session_id }),
    });
    state.deal = data.deal;
    renderDeal();
    show("checkout-output", data);
    show("claim-output", data.claim);
  } catch (error) {
    alert(error.message);
  }
}

async function fetchClaim() {
  try {
    const userId = requireUser();
    if (!state.deal) throw new Error("Select a deal first.");
    const data = await api(
      `/api/deals/${state.deal.id}/claim?user_id=${userId}`,
    );
    show("claim-output", data.claim);
  } catch (error) {
    alert(error.message);
  }
}

async function boot() {
  $("mock-login").addEventListener("click", () => mockLogin().catch((e) => alert(e.message)));
  $("request-phone").addEventListener("click", () => requestPhone().catch((e) => alert(e.message)));
  $("verify-phone").addEventListener("click", () => verifyPhone().catch((e) => alert(e.message)));
  $("setup-totp").addEventListener("click", () => setupTotp().catch((e) => alert(e.message)));
  $("confirm-totp").addEventListener("click", () => confirmTotp().catch((e) => alert(e.message)));
  $("refresh-nodes").addEventListener("click", () => loadNodes().catch((e) => alert(e.message)));
  $("counter-deal").addEventListener("click", counterDeal);
  $("accept-deal").addEventListener("click", acceptDeal);
  $("reject-deal").addEventListener("click", rejectDeal);
  $("checkout").addEventListener("click", createCheckout);
  $("mock-pay").addEventListener("click", mockPay);
  $("claim").addEventListener("click", fetchClaim);

  try {
    const health = await api("/api/health");
    state.devMode = Boolean(health.dev_mode);
  } catch (_) {
    state.devMode = false;
  }
  try {
    await loadNodes();
  } catch (error) {
    show("nodes", error.message);
  }
}

boot();
