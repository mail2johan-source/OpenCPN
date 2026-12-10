import pytest
from fastapi.testclient import TestClient

from app.backends.mock import MockBackend
from app.main import create_app


@pytest.fixture
def client(tmp_path):
    with TestClient(create_app(MockBackend(tmp_path / "data.json"))) as c:
        yield c


ORDER = {
    "customer_number": "1",
    "your_reference": "Anna",
    "rows": [{"article_number": "A100", "quantity": 2}, {"description": "Leverans före lunch"}],
}


def test_create_order_fills_article_data(client):
    r = client.post("/api/orders", json=ORDER)
    assert r.status_code == 201, r.text
    o = r.json()
    assert o["order_number"] == "1001"
    assert o["customer_name"] == "Andersson Bygg AB"
    assert o["rows"][0]["description"] == "Skruv 4x40, 200 st"
    assert o["rows"][0]["unit_price"] == 89.0
    assert o["total"] == 178.0
    assert o["order_date"]


def test_update_order_changes_rows(client):
    number = client.post("/api/orders", json=ORDER).json()["order_number"]
    changed = {**ORDER, "rows": [{"article_number": "B300", "quantity": 1, "unit_price": 1200}]}
    r = client.put(f"/api/orders/{number}", json=changed)
    assert r.status_code == 200, r.text
    o = client.get(f"/api/orders/{number}").json()
    assert len(o["rows"]) == 1 and o["total"] == 1200


def test_list_and_search(client):
    client.post("/api/orders", json=ORDER)
    client.post("/api/orders", json={**ORDER, "customer_number": "2"})
    assert [o["order_number"] for o in client.get("/api/orders").json()] == ["1002", "1001"]
    assert [o["order_number"] for o in client.get("/api/orders?q=café").json()] == ["1002"]


def test_persists_to_file(tmp_path):
    path = tmp_path / "data.json"
    with TestClient(create_app(MockBackend(path))) as c:
        c.post("/api/orders", json=ORDER)
    with TestClient(create_app(MockBackend(path))) as c:
        assert c.get("/api/orders/1001").status_code == 200


@pytest.mark.parametrize("bad, status", [
    ({**ORDER, "customer_number": "999"}, 422),
    ({**ORDER, "rows": [{"article_number": "NOPE", "quantity": 1}]}, 422),
    ({**ORDER, "rows": [{"article_number": "A100", "quantity": 0}]}, 422),
    ({**ORDER, "rows": []}, 422),
])
def test_validation(client, bad, status):
    r = client.post("/api/orders", json=bad)
    assert r.status_code == status
    assert r.json()["detail"]


def test_missing_order_is_404(client):
    assert client.get("/api/orders/9999").status_code == 404
    assert client.put("/api/orders/9999", json=ORDER).status_code == 404


def test_basic_auth(tmp_path, monkeypatch):
    monkeypatch.setenv("APP_USERNAME", "kontor")
    monkeypatch.setenv("APP_PASSWORD", "hemligt")
    with TestClient(create_app(MockBackend())) as c:
        assert c.get("/api/orders").status_code == 401
        assert c.get("/api/orders", auth=("kontor", "hemligt")).status_code == 200
