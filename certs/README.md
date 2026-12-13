# Root certificates

`roots.pem` holds the public root certificates VitaDrop trusts when it talks to
GitHub over HTTPS (to check for and download game updates). They're copied from
the standard Mozilla list (Ubuntu's `ca-certificates`), keeping only the big
certificate authorities GitHub and its download servers use. The Vita's own
certificate list is too old for GitHub, so VitaDrop brings its own.

If downloads ever fail with a certificate error, a newer copy of these files
(or a root that's missing here) is the fix.
