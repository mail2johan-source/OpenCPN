"""Datamodeller som används av API:t och av backend-implementationerna."""
from __future__ import annotations

from datetime import date
from typing import Optional

from pydantic import BaseModel, Field, model_validator


class OrderRow(BaseModel):
    article_number: str = ""
    description: str = ""
    quantity: float = 0
    # None = låt Visma (eller mock-backenden) hämta priset från artikeln.
    unit_price: Optional[float] = None

    @model_validator(mode="after")
    def _check(self) -> "OrderRow":
        if self.article_number and self.quantity <= 0:
            raise ValueError(f"Antal måste vara större än 0 för artikel {self.article_number}")
        if not self.article_number and not self.description:
            raise ValueError("En rad måste ha artikelnummer eller text")
        return self

    @property
    def total(self) -> float:
        return round((self.unit_price or 0) * self.quantity, 2)


class OrderIn(BaseModel):
    customer_number: str = Field(min_length=1)
    order_date: Optional[date] = None
    delivery_date: Optional[date] = None
    your_reference: str = ""
    our_reference: str = ""
    rows: list[OrderRow] = Field(min_length=1)


class Order(OrderIn):
    order_number: str
    customer_name: str = ""
    total: float = 0


class OrderSummary(BaseModel):
    order_number: str
    customer_number: str
    customer_name: str = ""
    order_date: Optional[date] = None
    total: float = 0


class Customer(BaseModel):
    number: str
    name: str


class Article(BaseModel):
    number: str
    name: str
    price: Optional[float] = None
