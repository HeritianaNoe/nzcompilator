# NZ Compiler (nzc)

Compilateur pour le langage NZ (syntaxe inspirée de Dart / C# / Java, avec support de classes, interfaces, structs, tableaux, maps, etc.) ciblant LLVM IR.

## Build

### Prérequis
- Clang / GCC
- LLVM (développement) : `llvm-config` disponible

```bash
make
# ou
mkdir build && cd build
cmake ..
make
```

### Run sample
```bash
make run-sample
```

## Usage
```bash
./nzc fichier.nz -o sortie.ll [--bc sortie.bc]
clang -O2 sortie.ll nz_runtime.o -o app
./app
```

## Corrections apportées (revue senior)
- Ownership de l'arena corrigée (prog.arena)
- Accès arena dans sema : passage par pointeur
- Cleanup des symboles sémantiques
- map_get ne crée plus d'entrée à la lecture
- Vérifications NULL sur malloc/realloc de base
- Feature test macros pour strdup (C17)
