(async () => {
  const { browse, page } = globalThis;
  const status = await browse.status();
  const helium = status.extension?.browsers?.find(
    (browser) => browser.connected && browser.id.startsWith("helium-"),
  );
  if (!helium) return JSON.stringify({ offline: true });

  try {
    await browse.navigate({
      browser: helium.id,
      group: "Desktop Twitch",
      url: "https://www.twitch.tv/directory/following/live",
      waitUntil: "domcontentloaded",
      timeout: 3000,
    });
    const result = await page.evaluate(async () => {
      const { document, location } = window;
      const deadline = Date.now() + 3500;
      let seen = 0;
      let changed = 0;
      while (Date.now() < deadline) {
        const section = document.querySelector("#following-page-main-content");
        if (document.querySelector('[data-a-target="login-button"]'))
          return { signedOut: true };
        if (section && location.pathname === "/directory/following/live") {
          const cards = section.querySelectorAll("article");
          if (cards.length !== seen) {
            seen = cards.length;
            changed = Date.now();
            section
              .querySelector(".scrollable-trigger__wrapper")
              ?.scrollIntoView();
          } else if (seen && Date.now() - changed >= 800) {
            return { streams: [...cards].map(readCard) };
          } else if (
            !seen &&
            /no (live channels|one is live)|nobody is live|aren.t any live channels/i.test(
              section.innerText,
            )
          ) {
            return { streams: [] };
          }
        }
        await new Promise((resolve) => window.setTimeout(resolve, 100));
      }
      throw new Error("Twitch live channels unavailable");

      function readCard(card) {
        const link = card.querySelector(
          'a[data-a-target="preview-card-image-link"]',
        );
        const login = link?.pathname.match(/^\/(\w+)$/)?.[1];
        const count = link?.innerText.match(
          /(\d[\d,]*(?:\.\d+)?)([KM]?) viewers?\b/i,
        );
        if (!login || !count) throw new Error("Unrecognized Twitch channel");
        const image = card.querySelector(
          '[data-test-selector="preview-card-avatar"] img',
        );
        const scale = { K: 1000, M: 1000000 }[count[2].toUpperCase()] ?? 1;
        return {
          login,
          name: image?.alt || login,
          viewers: Math.round(Number(count[1].replaceAll(",", "")) * scale),
          display: count[1] + count[2],
          image: image?.src,
        };
      }
    });
    return JSON.stringify(result);
  } finally {
    await page.close();
  }
})();
