// A link back to the project page, first among the top bar's right buttons.
(function () {
  var right = document.querySelector(".right-buttons");
  if (!right) return;
  var a = document.createElement("a");
  a.className = "mp-home";
  a.href = "/";
  a.title = "masterpieceorgan.com";
  a.textContent = "masterpieceorgan.com";
  right.insertBefore(a, right.firstChild);
})();

// Two manuals side by side: the released program's at /docs/ and the next
// version's, built from dev, at /docs/0.12/. Tabs above the page switch
// between them. The pages workflow fills in both labels.
(function () {
  var stable = "@MP_STABLE@", next = "@MP_NEXT@";
  if (stable.charAt(0) === "@" || next.charAt(0) === "@") return;
  var main = document.querySelector(".content main");
  if (!main) return;
  var inNext = location.pathname.indexOf("/docs/0.12/") === 0;
  var bar = document.createElement("nav");
  bar.className = "mp-versions";
  [[stable, "/docs/", !inNext], [next, "/docs/0.12/", inNext]].forEach(function (t) {
    var a = document.createElement("a");
    a.href = t[1];
    a.textContent = t[0];
    if (t[2]) a.className = "mp-current";
    bar.appendChild(a);
  });
  main.insertBefore(bar, main.firstChild);
})();
