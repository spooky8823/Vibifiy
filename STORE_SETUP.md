# Vibifiy Store setup

The app catalog and release downloads are read directly from this repository's GitHub content and Releases API.

## Enable reviews, bug reports, likes, votes, and image uploads

1. Open the Supabase project used by the existing Vibifiy website.
2. Open **SQL Editor** and create a new query.
3. Paste the full contents of [store-schema.sql](store-schema.sql) and run it once.
4. Open the hosted website and visit **Apps**.

The SQL creates app-specific review and bug-report tables, unique per-browser vote records, vote-count triggers, and the public image bucket. The website uses the existing Supabase public/publishable key; no service-role key belongs in browser code.

## App availability

- **Vibrium:** the rolling release is linked from the latest published vibrium-latest release.
- **VibiPass:** platform installers and portable builds are linked from the latest VibiPass release.
- **VibiClaw:** the repository has a build workflow, but no published release asset was present when the store was implemented. The page links to its source until a release is published.

## Branding

The repository contains logo.jpg, not logo.png, so the store reuses the existing logo.jpg asset. VibiPass and Vibrium use their checked-in app icons. VibiClaw has no dedicated app icon in the repository and therefore uses the requested single placeholder symbol.
