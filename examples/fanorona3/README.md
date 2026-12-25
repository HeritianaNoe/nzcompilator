# Fanorona 3 (Lakabetelo) — NZ

Version console du jeu Fanorona 3, convertie depuis le projet Flutter/Dart `lakabetelo` vers le langage **NZ**.

## Contenu

- `main.nz` : logique complète (plateau, règles, Minimax AI, boucle de jeu console)

## Compilation / exécution

```bash
nzc run main.nz
# ou
nzc build main.nz -o fanorona3
./fanorona3
```

## Règles

- Plateau 3×3
- 3 pions Blancs (O) et 3 Noirs (X)
- Déplacement vers une case vide adjacente (orthogonal + diagonal selon parité)
- Victoire : 3 alignés (ligne / colonne / diagonale) ou adversaire sans coup légal

## Contrôles

- Saisir l'index `0..8` ou `r c` (ex. `0 1`)
- Vous jouez Blanc (O), l'IA joue Noir (X) avec Minimax (profondeur 6)

## Notes techniques

- Pas d'interface graphique (demande utilisateur)
- `import nz.math` pour `Math.random()`
- `import nz.system` (disponible)
- `readLine()` / `write()` pour l'I/O console
