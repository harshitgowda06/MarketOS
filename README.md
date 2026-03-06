# MarketOS — Supermarket Inventory & Checkout System

A self-contained C++ application that runs a local HTTP server and serves a
full-featured browser-based GUI at **http://localhost:8080**.

No external libraries required — only a standard C++17 compiler.

---

## Build

```bash
# Option 1 — Makefile
make

# Option 2 — Direct
g++ -std=c++17 -O2 -o marketos main.cpp -lpthread
```

## Run

```bash
./marketos                        # default port 8080, db = inventory.json
./marketos 9000                   # custom port
./marketos 9000 mystore.json      # custom port + custom database file
```

Then open **http://localhost:8080** in any browser.

---

## Architecture

```
┌─────────────────────────────────────┐
│  Browser (Chrome / Firefox / Safari)│
│  HTML + CSS + JavaScript SPA        │
└───────────────┬─────────────────────┘
                │  HTTP REST (fetch API)
                │  AJAX polling every 5s
┌───────────────▼─────────────────────┐
│  C++ HTTP Server (POSIX sockets)    │
│  ├── GET  /                         │  Serves embedded SPA HTML
│  ├── GET  /api/products             │  List all products
│  ├── POST /api/products             │  Add product → auto barcode
│  ├── PUT  /api/products/:id         │  Update product
│  ├── DEL  /api/products/:id         │  Remove product
│  ├── POST /api/checkout             │  Process purchase
│  └── GET  /api/stats                │  Dashboard stats
└───────────────┬─────────────────────┘
                │
┌───────────────▼─────────────────────┐
│  inventory.json  (persistent DB)    │
│  Auto-saved on every mutation       │
└─────────────────────────────────────┘
```

---

## REST API Reference

| Method | Endpoint              | Body / Notes                              |
|--------|-----------------------|-------------------------------------------|
| GET    | `/api/products`       | Returns JSON array of all products        |
| GET    | `/api/products/:id`   | Single product by barcode                 |
| POST   | `/api/products`       | `{name, category, price, quantity}`       |
| PUT    | `/api/products/:id`   | `{name, category, price, quantity}`       |
| DELETE | `/api/products/:id`   | Removes product                           |
| POST   | `/api/checkout`       | `{items:[{barcode,quantity},...]}` → receipt |
| GET    | `/api/stats`          | `{products, totalUnits, lowStock, inventoryValue}` |

---

## Features

### Inventory / Database Page
- Spreadsheet-style editable table — **double-click** any cell to edit inline
- Sort by any column (click header)
- Search by name or barcode
- Filter by category
- Add / Edit (modal) / Delete products
- Quick "Add to Cart" button per row
- Export to CSV

### Dashboard
- Live stats: product count, units, low stock alerts, inventory value
- Low-stock alert list
- Category breakdown
- Most-stocked products

### Checkout Page
- Barcode scanner input (type barcode or partial product name + Enter)
- Real-time cart with editable quantities
- Running total with live receipt preview

### Payment
- **Cash**: enter tendered amount, live change calculation
- **Card**: 16-digit card input, simulated 1.2s approval
- Full itemised receipt with timestamp (printable)

### Real-Time Sync
- Frontend polls `/api/products` every 5 seconds
- All mutations (add, edit, delete, checkout) immediately write to `inventory.json`
- Multiple browser tabs stay in sync via polling

---

## Classes

| Class           | File       | Responsibility                              |
|-----------------|------------|---------------------------------------------|
| `Json`          | main.cpp   | Zero-dependency JSON serialiser/parser      |
| `Product`       | main.cpp   | Product data model                          |
| `Database`      | main.cpp   | Inventory CRUD + JSON persistence           |
| `HttpServer`    | main.cpp   | POSIX socket HTTP server, route matching    |
| `HttpRequest`   | main.cpp   | Parsed HTTP request                         |
| `HttpResponse`  | main.cpp   | HTTP response builder                       |

---

## Requirements
- Linux / macOS (POSIX sockets)
- g++ with C++17 support (`g++ --version` ≥ 7)
- `-lpthread` (standard, always available)
- No external libraries needed
