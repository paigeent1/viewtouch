# Going live (BHDAN and HCA)

The owner, 2026-12-15: "We will be wiping all data from 10/29 to present and import ILSA when we go live. These
beta days have been helpful. There have been gift sales that we are not ringing in vt and will need to export
patronpal stuff and bring into vt at that time as well."

## At each store, on go-live day (before the first sale)

1. **Update** to the newest build (`vt-update-stores`), and check `vt-status`.
2. **Look first:** `vt-wipe-transactions --dry-run`. It lists what goes (every check, refund, business day,
   drawer, punch, gift card activity, customers' visits/points/house charges from the beta) and what stays (items
   and prices, departments, pages, staff and PINs, customers, settings, taxes, pictures, schedule, inventory,
   label templates, the ILSA history file). A full backup is made first in `~/vt-backups/before-wipe-<time>/`.
3. **Wipe the beta:** `vt-wipe-transactions --keep-gift-balances no`. Gift card balances go back to before the beta
   (gift sales during the beta were rung in PatronPal, not ViewTouch, so ViewTouch's balances aren't right).
   New checks start at 100001 (`--next-check N` for another number).
4. **ILSA:** the final ILSA export, then `vt-ilsa-history EXPORT` (history and the tie-out), and the price book
   (`vt-ilsa-pricebook`) so prices and costs are ILSA's of that day.
5. **PatronPal gift cards:** the ~1,100 PatronPal cards were already imported once, at the start of the beta
   (about 2026-10-29; they show as "Imported", dated 2026-01-01, with their PIN, For and By). The wipe keeps
   them. What's left: their balances moved in PatronPal during the beta (gift sales weren't rung in ViewTouch),
   so on go-live day, after the last PatronPal gift sale, a fresh PatronPal export updates each card's balance
   (and adds cards sold since). The first import wasn't done with a script in this repository: re-use it if it
   was saved (Neil's folder or the Pi), or Bob builds one against the export, with a dry run listing every
   change.
6. **Check:** a test sale and refund on a training check; a gift card balance looked up against PatronPal;
   `vt-status` on both stores.

## Not wiped

The End of Day PDFs already in Dropbox (POS project/EOD Reports) stay there as the beta's record; the wipe's
backup folder keeps the beta's database.
