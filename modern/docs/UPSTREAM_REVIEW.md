# Upstream review tracker

Twice a month Bob (Claude) reviews what official ViewTouch (github.com/ViewTouch/viewtouch, branch main)
changed and recommends what to bring over. Reviews are in `modern/docs/upstream-reviews/<date>.md`.
The fork no longer shares history with upstream, so anything worth having is copied by hand.

Last reviewed upstream commit: 9ed9cf4a (2026-12-03)

Last review run: 2027-01-01 (nothing new upstream)

## Already ported or being ported
- Loss alerts / Loss Watch (upstream 0fcfc34), Find My Printers (30e6949), the profit coach (780f5b2) and their
  manual text (31f6b05, ac2ead3): ported 2026-11-15 on branch helper/upstream-ports (on main since).
- Earlier groups: see the "Upstream sync ledger" in `modern/vt-modern-development-notes.md`.
- Security: 50cfaae5, 5166c486, 87796104 and parts of 74694b69: ported 2026-12-12. Still open: 13c6bb32's
  "PIN in use" counted as a wrong PIN.
