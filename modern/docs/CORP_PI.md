# The Corp Pi (plan, started 2026-12-11)

The owner (2026-12-11): "a vt corp pi. I want to be able to pull reports, push price changes, update settings,
pull timesheets, set schedules. BH zone and HCA zone and potential other zones. This pi will not need to ring
sales currently, but might run web-based or wholesale sales."

## Decisions so far (owner, 2026-12-11)

- **Where:** at BH first. The owner asked (2026-12-11 8:45) about a **Samsung Series 7 Slate** (x86_64 tablet PC)
  running Linux instead of a Pi, movable to any store or remote over the UniFi UDM's VPN. It works with the plan:
  ViewTouch, `vt-install` (Debian) and `get-qt.sh` (linux_x64) all build on x86_64. What it needs: a **fixed VPN
  address** (a UniFi WireGuard client with a reserved IP, or the site-to-site network), so the stores always send
  to the same address; the transfers link already waits and resends while it's away or asleep. A device that
  travels holds every store's reports: **full-disk encryption** (LUKS) at install. No suspend while plugged in.
- **Decided (2026-12-11 8:50): the Slate is the Corp machine.** Today it runs Windows: it gets Debian 13 (amd64,
  Xfce, encrypted LVM, user `pi`, hostname `vt-corp`) from a USB stick. The sites are joined by UniFi
  site-to-site VPN; the Slate gets a UDM WireGuard client with a reserved address.
- **Zones:** a zone is a brand's stores. **BH zone:** every Buttheads retail store (BHDAN today). **HCA zone:**
  every bar (HCA today). A zone shares its prices and its settings; each store keeps its own employees, drawers,
  checks and sales.
- **All four jobs** are wanted: reports, timesheets + schedules, price changes, settings.
- **Screens** (the owner wasn't sure; Bob's call): **both, each where it's already strongest.** Reports and
  timesheets are read in a **browser** (the vt-reports web page, already built, run on the Corp Pi itself);
  anything that changes a store (prices, schedules, settings) is done on **ViewTouch screens** on the Corp Pi
  (the Mass Updates, Schedule and Settings screens the stores already have), so nothing new has to be learned.
  Web/wholesale selling later fits the web side.

## How it fits what's built

Nothing in a store changes how it rings sales. The Corp Pi is **one more store** in each store's *Other stores*
list (MASS_UPDATES_STORES.md, "Corporate Pi later"), short name **CORP**, using the link that's already there:
files in `<data>/transfers/outbox/<STORE>/`, sent over ssh by `vt-send-transfers`, read by the other side every
20 seconds. The stores never open a port to the Corp Pi or the reverse beyond the ssh the update scripts use.

## Phases

0. **The Pi** (today). Raspberry Pi OS, hostname `vt-corp-pi`, user `pi`. `vt-install "VT Corp"` then
   `vt-qt612 install` (the same Qt 6.12 the stores run). BHDAN's ssh key on it, its key on BHDAN and HCA
   (`vt-update-stores` already updates more than one Pi: the Corp Pi is added to its list).
   ViewTouch on it runs `--serve` like a store but rings nothing.
1. **Reports + timesheets, pulled** (read-only, safe first). Apache + PHP on the Corp Pi serving `web/vt-reports`
   on the store network only; each store runs `vt-web-reports --add http(s)://vt-corp-pi/vt-reports/upload.php
   <token>` (the stores already make every report with `vtmodern --export-reports`). Every report, both stores,
   one login, updated every 15 minutes. Timesheets: the Time Clock report is one of them; a payroll export
   (hours by employee by week, both stores) is the first new report.
2. **Prices, pushed, by zone.** The Corp Pi gets the BH price book (`vt-copy-store` from BHDAN, then its sales
   data wiped). The Corp Pi's Mass Updates makes change sets as today, sent to each store of the zone. **Open
   question for the owner:** today each store takes its prices straight from ILSA (decided 2026-12-01). Either
   ILSA stays the source and Corp only pushes what ILSA doesn't (house prices, buydowns, promotions), or Corp
   takes over the price book. Not decided.
3. **Schedules, pushed.** A new file kind, `viewtouch-schedule` v1: a week's shifts for one store, made on the
   Corp Pi's Schedule screen with that store's employees (sent up by the store as `viewtouch-employees`), applied
   at the store like a schedule typed there.
4. **Settings, pushed, by zone.** A new file kind, `viewtouch-settings` v1: only named, zone-wide settings (tax
   rates, receipt text, discounts, loyalty, cash discount...), never a store's own hardware, printers, drawers or
   staff. The store shows what will change and a manager applies it (the same as change sets kept for a person).
5. **Later:** the single customer list (replaces store-to-store customer sharing), web/wholesale sales on the Corp
   Pi, more zones and stores.

## Not on the Corp Pi, ever

Card numbers, gift card PINs and ID details (vt-web-reports already never sends them). Passwords and tokens stay
in `~/.config/viewtouch` on each Pi, never in Git.
