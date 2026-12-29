# Vibifiy Store setup

The website is a static site hosted from the repository root. The catalogue reads release metadata and downloads directly from the GitHub Releases API. Project documentation is loaded from each application's README.

## Enable community features

The project already has a Supabase project at `https://pmpvchacduibmciylhni.supabase.co`. The website must use its **publishable/anon key**, never the service-role or secret key.

1. In Supabase Dashboard, open **Project Settings → API**.
2. Copy the publishable key (or legacy anon public key).
3. Put it in `store-config.js` as the value of `supabaseAnonKey`.
4. Open **SQL Editor**, paste the contents of `store-schema.sql`, and run it once.
5. Reload the website.

The SQL creates public read/post tables, unique vote records, vote-count triggers and a public image bucket limited to 5 MB PNG/JPG/WEBP uploads. Keep the Supabase secret key out of all browser files and GitHub commits.

## Project availability

- **VibiClaw:** no application icon or published release asset was found. Its page links to source until a release is available.
- **VibiPass:** latest published release is v1.0.97 with macOS DMG, Linux DEB/TAR.GZ and Windows installer/portable ZIP.
- **Vibrium:** latest rolling release provides `Vibrium_snapshot.zip`.

The logo in this repository is `logo.jpg`, so the site uses that asset.
