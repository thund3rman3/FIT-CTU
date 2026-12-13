# Segmenter 18 — C++ code, XML and sample data

## Česky

Balík pro NI-ROZ / ANI-ROZ obsahuje zdrojové kódy v C++, konfigurace XML,
pět mozaik a 16 fotografií BSDS. Starou binární knihovnu VR nahrazuje zdrojový
kód. Neobsahuje předem přeložený program; potřebujete překladač s podporou C++17.

### Windows a Visual Studio Code

1. Rozbalte celý ZIP a ve VS Code otevřete složku `segmenter18-cpp-data`.
2. Nainstalujte rozšíření **C/C++ od Microsoftu** a **Visual Studio 2022** nebo
   **Build Tools** se sadou **Desktop development with C++**. Samotné VS Code
   překladač neobsahuje. Připravený skript instalaci překladače vyhledá automaticky.
3. V nabídce Run and Debug vyberte **Run C++ segmenter (choose XML)** a stiskněte
   **F5**. Program se přeloží a v záložce **Terminal** nabídne XML soubory.
4. Na řádku `XML>` zadejte číslo, například `1`, nebo název, například `bsds.xml`,
   a stiskněte Enter. Volbu zadávejte do Terminal, ne do Debug Console.

### Linux / MinGW

Z kořenové složky balíku spusťte:

```sh
make
./segmenter
```

Na Windows s MSVC lze překlad spustit také příkazem
`.vscode\build-msvc.cmd` a potom `.\segmenter.exe`.

### Výběr dat a výsledky

| XML | Co zpracuje | Výsledky |
| --- | --- | --- |
| `segmenter-smoke.xml` | Jednu mozaiku; rychlá kontrola spuštění | `smoke/seg.png`, `smoke/overlay.png`, `smoke/edges.png` |
| `segmenter.xml` | Všech pět přiložených mozaik | `results/` |
| `bsds.xml` | Všech 16 přiložených fotografií | `bsds/seg_*.png`, `bsds/emb_*.jpg`, `bsds/edge_*.png` |
| `colour_large.xml` | Plný benchmark s 80 mozaikami; data nejsou v tomto ZIPu | `results/` |

Pro jiný balík zadejte cestu k jeho XML. Relativní cesty k obrázkům a výstupům
se počítají od složky vybraného XML. Při chybné volbě se program zeptá znovu;
`q` výběr zruší. XML lze předat i přímo: `.\segmenter.exe bsds.xml` nebo
`./segmenter bsds.xml`. V tom případě se program na konfiguraci neptá.

Výpis v terminálu potvrzuje načtení obrázků, kroky segmentace a uložení souborů.
Zůstává také v `segmenter-run.log` ve složce, ze které byl program spuštěn.
`SUCCESS` znamená, že se zpracovaly a uložily všechny obrázky uvedené v XML,
nikoli že segmentace má dobrou přesnost. Při chybě čtení nebo ukládání se běh zastaví.

Mapa `seg*.png` obsahuje přímo čísla tříd, proto může v běžném prohlížeči vypadat
skoro černá. Pro rychlou vizuální kontrolu otevřete obrázek s hranicemi: ve smoke
testu `smoke/overlay.png`, v BSDS `bsds/emb_*.jpg`, u mozaik `results/emb*.png`.

### Co mají studenti upravovat

Základní příznaky počítá `Segmenter::features()` v `Segmenter.cpp`.
Výpočet je záměrně jednoduchý a má být vylepšen. Vlastní implementaci lze také
napsat do připravené `MySegmenter::features()` v `main.cpp`; nejdřív odkomentujte
její deklaraci a tělo. Obsluhu XML a souborů najdete odděleně od výpočtu příznaků.

Pro Mosaic použijte celou odpovídající benchmarkovou sadu a její parametry.
Pět ukázkových mozaik ani BSDS nenahrazují 80obrázkový benchmark. Historický
`readme.txt` uvádí odkaz na plná data; aktuální postup ověřte na
[stránce cvičení](https://courses.fit.cvut.cz/NI-ROZ/tutorials/02/index.html)
a v pokynech Mosaic. Tento ZIP je balík kódů a vstupních dat, ne ZIP výsledků
pro odevzdání na Mosaic.


## Provenance and checks / Původ a kontroly

The original CVUT README is preserved as `readme.txt`; implementation details
and compatibility limits are in `PORTABLE_README.md`. The stb headers retain
their embedded licence notices. The BSDS XML uses the supplied JPEG dimensions:
`138078.jpg` and `157036.jpg` have 482 columns, the other photographs have 481.
The image files themselves have not been resized or modified.

`MANIFEST.json` records SHA-256 hashes of the packaged files. After building,
PowerShell 7 can run `./tests/check-startup.ps1` to check dataset selection and
error handling. Add `-FullDatasets` to process all five mosaics and all 16 BSDS
photographs. These checks do not establish equivalence with the historical
binary or benchmark accuracy.
