// The manual as one PDF, from mdBook's print page, for the site's Download.
// node manual-pdf.js <print.html> <out.pdf> [version]
// With a version, every page's footer names it and the page number.
const path = require('path');
const { chromium } = require('playwright');
(async () => {
  const browser = await chromium.launch();
  const page = await browser.newPage();
  await page.goto('file://' + path.resolve(process.argv[2]), { waitUntil: 'load', timeout: 120000 });
  const version = process.argv[4];
  const footer = version
    ? `<div style="width:100%;font-size:8px;color:#888;text-align:center;font-family:sans-serif">` +
      `Masterpiece ${version} manual &middot; page <span class="pageNumber"></span> of <span class="totalPages"></span></div>`
    : '';
  await page.pdf({ path: process.argv[3], format: 'A4', printBackground: true,
                   displayHeaderFooter: !!version, headerTemplate: '<div></div>', footerTemplate: footer,
                   margin: { top: '15mm', bottom: '15mm', left: '12mm', right: '12mm' }, timeout: 300000 });
  await browser.close();
})().catch((e) => { console.error(e); process.exit(1); });
