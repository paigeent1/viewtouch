# Going live (BHDAN and HCA)

The owner, 2026-12-15: "We will be wiping all data from 10/29 to present and import ILSA when we go live. These
beta days have been helpful. There have been gift sales that we are not ringing in vt and will need to export
patronpal stuff and bring into vt at that time as well."

## At each store, on go-live day (before the first sale)

1. **Update** to the newest build (`vt-update-stores`), and check `vt-status`.
2. **ILSA's history first:** ILSA's last sale is rung, its last Z run, and only then its last export made; then `vt-ilsa-history EXPORT` (history and
   the tie-out) and the price book (`vt-ilsa-pricebook`). First, because the check numbers go on from ILSA's last receipt.
3. **Look:** the wipe below with `--dry-run`. It lists what goes and what stays, and says ILSA's last receipt and the first
   ViewTouch number: check it against ILSA's last paper receipt. The same for the Z: ILSA's last one and ViewTouch's first. A full backup is made in the real run
   (`~/vt-backups/before-wipe-<time>/`).
4. **Wipe the beta** (BHDAN, the owner's choices 2026-12-22):
   `vt-wipe-transactions --keep-gift-balances no --clear-stock --wipe-invoices --next-check ilsa`
   Every check, day, drawer and punch of the beta goes; also the on hand counts (counted fresh by scanning) and the
   invoices received. The vendors, their item numbers and last costs stay. Gaylordsville, when it goes live: the same on its
   own Pi with `--store BHNM`.
5. **PatronPal gift cards:** done through 2026-12-21 (`vt-gift-update`, 2026-12-22; the
   wipe keeps those lines). On go-live day, after the last PatronPal gift sale: PatronPal's transactions from
   2026-12-22 on, made into a file for `vt-gift-update FILE` (look), then `--apply`.
6. **Inventory:** turn on Store Settings > Inventory > "Keep the on hand count of every retail item" (every item then starts
   at 0 and goes below 0 as it sells, until it's counted: the owner 2026-12-22).
7. **Check:** a test sale and refund on a training check; a gift card balance looked up against PatronPal;
   `vt-status` on both stores.

## Not wiped

The End of Day PDFs already in Dropbox (POS project/EOD Reports) stay there as the beta's record; the wipe's
backup folder keeps the beta's database.
