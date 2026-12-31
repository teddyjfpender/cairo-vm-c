import { hashLevel } from 'tstwo/core/src/stark/hash';

// Keep levels 0..19. Hash independent, aligned groups of leaves and
// regenerate the bottom few layers only for the requested openings.
export function compactTree(tree, rows) {
  const cut = 19,
    log = tree.log;
  function subtree(level, first, count) {
    let children;
    for (let l = log; l >= level; l--) {
      const scale = 2 ** (l - level),
        row = rows.get(l);
      children = hashLevel(count * scale, children, row && ((i) => row(first * scale + i)));
    }
    return children;
  }
  const top = new Uint8Array(32 * 2 ** cut);
  const batch = 2 ** (18 - (log - cut));
  for (let i = 0; i < 2 ** cut; i += batch) top.set(subtree(cut, i, batch), 32 * i);
  tree.levels[cut] = top;
  for (let l = cut - 1; l >= 0; l--)
    tree.levels[l] = hashLevel(2 ** l, tree.levels[l + 1], rows.get(l));
  tree.root = tree.levels[0];
  tree.openNode = (l, i) =>
    l > cut ? subtree(l, i, 1) : tree.levels[l].slice(32 * i, 32 * i + 32);
}
