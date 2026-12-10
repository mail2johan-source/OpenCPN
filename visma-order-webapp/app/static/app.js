"use strict";
const $ = (s, el = document) => el.querySelector(s);
const fmt = (n) => (n ?? 0).toLocaleString("sv-SE", { minimumFractionDigits: 2, maximumFractionDigits: 2 });
const form = $("#order-form");
let currentNumber = null;      // null = ny order
let articles = new Map();
let customers = new Map();

async function api(path, options = {}) {
  const res = await fetch(path, { headers: { "Content-Type": "application/json" }, ...options });
  const body = res.status === 204 ? null : await res.json().catch(() => null);
  if (!res.ok) {
    let d = body?.detail ?? res.statusText;
    if (Array.isArray(d)) d = d.map((e) => `${e.loc.slice(1).join(".")}: ${e.msg}`).join("; ");
    throw new Error(d);
  }
  return body;
}

function message(text, kind = "") { const m = $("#message"); m.textContent = text; m.className = kind; }

// --- orderlista -------------------------------------------------------------
async function loadOrders() {
  const q = encodeURIComponent($("#search").value);
  const tbody = $("#orders tbody");
  try {
    const orders = await api(`/api/orders?q=${q}`);
    tbody.replaceChildren(...orders.map((o) => {
      const tr = document.createElement("tr");
      tr.dataset.number = o.order_number;
      tr.classList.toggle("selected", o.order_number === currentNumber);
      for (const [v, cls] of [[o.order_number], [`${o.customer_number} ${o.customer_name}`], [o.order_date ?? ""], [fmt(o.total), "num"]]) {
        const td = document.createElement("td"); td.textContent = v; if (cls) td.className = cls; tr.append(td);
      }
      tr.addEventListener("click", () => openOrder(o.order_number));
      return tr;
    }));
    if (!orders.length) tbody.innerHTML = '<tr><td colspan="4">Inga ordrar hittades.</td></tr>';
  } catch (e) {
    tbody.innerHTML = ""; const td = document.createElement("td"); td.colSpan = 4; td.textContent = "Fel: " + e.message;
    tbody.append(document.createElement("tr")); tbody.firstChild.append(td);
  }
}

// --- formulär ---------------------------------------------------------------
function addRow(row = {}) {
  const tr = $("#row-template").content.firstElementChild.cloneNode(true);
  for (const k of ["article_number", "description", "quantity", "unit_price"]) {
    $(`[name=${k}]`, tr).value = row[k] ?? (k === "quantity" ? 1 : "");
  }
  $("[name=article_number]", tr).addEventListener("change", (e) => {
    const a = articles.get(e.target.value.trim());
    if (a) {
      const d = $("[name=description]", tr); if (!d.value) d.value = a.name;
      const p = $("[name=unit_price]", tr); if (!p.value && a.price != null) p.value = a.price;
    }
    updateTotals();
  });
  tr.addEventListener("input", updateTotals);
  $(".remove", tr).addEventListener("click", () => { tr.remove(); updateTotals(); });
  $("#rows tbody").append(tr);
  updateTotals();
}

function updateTotals() {
  let total = 0;
  for (const tr of $("#rows tbody").rows) {
    const sum = (+$("[name=quantity]", tr).value || 0) * (+$("[name=unit_price]", tr).value || 0);
    $(".row-total", tr).textContent = fmt(sum); total += sum;
  }
  $("#order-total").textContent = fmt(total);
}

function showForm(order) {
  currentNumber = order?.order_number ?? null;
  form.reset(); message("");
  $("#form-title").textContent = currentNumber ? `Order ${currentNumber}` : "Ny order";
  for (const k of ["customer_number", "order_date", "delivery_date", "your_reference", "our_reference"]) {
    form.elements[k].value = order?.[k] ?? "";
  }
  if (!order) form.elements.order_date.value = new Date().toISOString().slice(0, 10);
  $("#customer-name").value = order?.customer_name ?? "";
  $("#rows tbody").replaceChildren();
  (order?.rows?.length ? order.rows : [{}]).forEach(addRow);
  form.hidden = false; $("#empty-hint").hidden = true;
  document.querySelectorAll("#orders tr").forEach((tr) => tr.classList.toggle("selected", tr.dataset.number === currentNumber));
  form.elements.customer_number.focus();
}

async function openOrder(number) {
  try { showForm(await api(`/api/orders/${encodeURIComponent(number)}`)); }
  catch (e) { alert("Kunde inte öppna order: " + e.message); }
}

function readForm() {
  const v = (k) => form.elements[k].value.trim();
  return {
    customer_number: v("customer_number"),
    order_date: v("order_date") || null,
    delivery_date: v("delivery_date") || null,
    your_reference: v("your_reference"),
    our_reference: v("our_reference"),
    rows: [...$("#rows tbody").rows].map((tr) => {
      const g = (k) => $(`[name=${k}]`, tr).value.trim();
      return { article_number: g("article_number"), description: g("description"),
               quantity: g("quantity") === "" ? 0 : +g("quantity"),
               unit_price: g("unit_price") === "" ? null : +g("unit_price") };
    }).filter((r) => r.article_number || r.description),
  };
}

form.addEventListener("submit", async (e) => {
  e.preventDefault();
  const save = $("#save"); save.disabled = true; message("Sparar…");
  try {
    const body = JSON.stringify(readForm());
    const order = currentNumber
      ? await api(`/api/orders/${encodeURIComponent(currentNumber)}`, { method: "PUT", body })
      : await api("/api/orders", { method: "POST", body });
    const wasNew = !currentNumber;
    showForm(order);
    message(wasNew ? `Order ${order.order_number} skapad.` : "Ändringarna är sparade.", "ok");
    loadOrders();
  } catch (err) {
    message("Kunde inte spara: " + err.message, "error");
  } finally { save.disabled = false; }
});

// --- uppslag ----------------------------------------------------------------
async function loadLookups() {
  const [cs, as] = await Promise.all([api("/api/customers"), api("/api/articles")]);
  customers = new Map(cs.map((c) => [c.number, c]));
  articles = new Map(as.map((a) => [a.number, a]));
  const opts = (items) => items.map((i) => { const o = document.createElement("option"); o.value = i.number; o.label = i.name; return o; });
  $("#customer-list").replaceChildren(...opts(cs));
  $("#article-list").replaceChildren(...opts(as));
}
form.elements.customer_number.addEventListener("change", (e) => {
  $("#customer-name").value = customers.get(e.target.value.trim())?.name ?? "";
});

let searchTimer;
$("#search").addEventListener("input", () => { clearTimeout(searchTimer); searchTimer = setTimeout(loadOrders, 250); });
$("#new-order").addEventListener("click", () => showForm(null));
$("#add-row").addEventListener("click", () => addRow());
$("#cancel").addEventListener("click", () => {
  form.hidden = true; $("#empty-hint").hidden = false; currentNumber = null; loadOrders();
});

loadOrders();
loadLookups().catch((e) => console.warn("Kunde inte hämta kunder/artiklar", e));
