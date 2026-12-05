# TOOLCHAIN — what Breakbones actually runs on

**Repo:** `mhvnsnt/Breakbones-hall-of-meat` (PUBLIC) · **Set up:** 2026-12-04, from a live inventory of the repo read the same day (root tree, commits, open PRs/issues, `package.json`, `src/`, and the repo's own `AGENTS.md` / `HANDOFF.md` / `WORKING-METHOD.md`) · Every entry below was read from `package.json`, `vite.config.ts`, `tsconfig.json`, `metadata.json`, or the root tree on 2026-12-04. If it is not in those files, it is not claimed here.

---

## The stack

| Layer | Tool | Version (as written in `package.json`) |
|---|---|---|
| Language | TypeScript | `^7.0.2` (dev), target ES2022, `jsx: react-jsx` |
| UI | React + React DOM | `^19.0.1` |
| Build / dev server | Vite | `^8.3.0`, with `@vitejs/plugin-react` `^6.1.1` |
| 3D | Three.js | `^0.186.1` (`@types/three` `^0.186.0`) |
| CSS | Tailwind CSS | `^4.3.3`, via `@tailwindcss/vite` `^4.3.3` + `autoprefixer` |
| Animation (UI) | motion | `^12.23.24` |
| Icons | lucide-react | `^0.546.0` |
| Effects | canvas-confetti | `^1.9.4` |
| Server / env | express `^4.21.2`, dotenv `^17.2.3`, tsx `^4.21.0` | present in deps; `metadata.json` declares a server-side Gemini capability |
| AI | @google/genai | `^2.4.0` |

## Scripts (complete list, from `package.json`)

| Script | Does |
|---|---|
| `npm run dev` | `vite --port=3000 --host=0.0.0.0` |
| `npm run build` | `vite build` |
| `npm run preview` | `vite preview` |
| `npm run lint` | `tsc --noEmit` (this repo's "lint" is the type check — there is no ESLint config in the tree) |
| `npm run clean` | removes `dist/` and `server.js` |

There is **no test script** and no test runner in the dependency list.

## Package manager — an open ambiguity

`bun.lock` is committed, but every script is written npm-style and the 2026-12-04 sweep installed with npm (`--legacy-peer-deps` required). The repo names no standard. Picking one is `WORK_QUEUE.md` item 4 — until then, say which one you used in your PR.

## Config files present

`vite.config.ts` (React + Tailwind plugins, `@` alias to repo root, HMR disabled when `DISABLE_HMR=true` — an AI Studio environment note in the file's own comments), `tsconfig.json` (bundler module resolution, `noEmit`), `index.html` (title "Breakbones: Hall of Meat 3D"), `metadata.json` (app name/description, `MAJOR_CAPABILITY_SERVER_SIDE_GEMINI_API`), `.env.example` (`GEMINI_API_KEY`, `APP_URL` — placeholders only).

## Environment and secrets

- `.env` is git-ignored (`.gitignore` covers `.env*` except `.env.example`). **Never commit a real key.** This repo is public.
- The Gemini key is injected at runtime by the hosting environment per `.env.example`'s own comments; an agent never writes a key value into a file, doc, PR, or chat.

## Not present (verified by the root-tree read, 2026-12-04)

No `.github/` (no CI), no README, no ESLint/Prettier config, no test framework, no Dockerfile, no deploy config.
