# JitterLab website

Single-page explainer for every component in JitterLab. Built with Next.js 16
(App Router, static export) and React 19; no backend, no database, no runtime
dependencies beyond a static host.

Live: <https://aman-ali07.github.io/JitterLab/>

## What it covers

- Hero with the WebGL "Silk" shader background (`components/ShaderBackground.tsx`)
- Nine-stage packet pipeline with per-stage module ownership and invariants
- Filterable atlas of all 16 components (core, pipeline, measurement, tooling)
- Real verified-v1 benchmark numbers with raw / buffered / compare views
- Verification gates, scope limits and non-goals, and copyable install commands

All numbers shown on the site come from the committed evidence bundle in
[`benchmarks/results/v1/`](../benchmarks/results/v1/manifest.json) and
[`docs/PERFORMANCE.md`](../docs/PERFORMANCE.md).

## Local development

```sh
cd site
npm ci
NEXT_PUBLIC_BASE_PATH=/JitterLab npm run dev
```

Open <http://localhost:3000/JitterLab>.

## Production build

```sh
cd site
NEXT_PUBLIC_BASE_PATH=/JitterLab npm run build
```

The static site is written to `site/out/` (ignored by git). To build outside the
repository tree, copy `site/` to a scratch directory first; `node_modules`,
`.next`, and `out` stay untracked.

## Deployment

Pushing changes under `site/**` to `main` triggers
[`.github/workflows/pages.yml`](../.github/workflows/pages.yml), which builds
the static export and deploys it to GitHub Pages. Set `NEXT_PUBLIC_BASE_PATH`
to the Pages base path (`/JitterLab` by default) when building for a project
site, or leave it empty for a root/custom domain.
