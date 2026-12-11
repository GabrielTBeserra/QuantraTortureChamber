# my-app

A desktop app built with [Quantra](https://github.com/GabrielTBeserra/Quantra) — native system WebView + Vite frontend.

## Commands

```bash
npm run dev       # Vite dev server + native window with HMR
npm run build     # Compile the C++ backend (Release) and bundle the frontend
npm run package   # Produce a distributable bundle in out/
```

## Structure

```
my-app/
├── src/                  # Frontend (Vite)
├── src-cpp/
│   ├── main.cpp          # Native backend entry point
│   └── quantra/          # Vendored Quantra C++ core (no external clone needed)
├── quantra.config.json   # Window config (title, size, URL)
└── package.json          # Frontend deps + quantra-api / quantra-cli
```

Config path override: set `QUANTRA_CONFIG=/path/to/quantra.config.json` to point the backend at a specific config file.
