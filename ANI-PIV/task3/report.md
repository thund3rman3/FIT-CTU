# Úkol 3: Klasifikace bbuněk pomocí CNN

Řešení je implementováno v notebooku `task3.ipynb`, který sjednocuje čtyři hlavní fáze rozdělené do samostatných modulů:
1. **Příprava dat a syntéza defektů (utils3.py):** Rozdělení datasetu a generování párových snímků, rozmazání pomocí inpaintingu.
2. **Binární klasifikace (CNN.py):** Trénování a porovnání vlastní konvoluční sítě (`CustomCNN`) a předtrénované architektury `ResNet18` (ve variantě *frozen* i *fine-tuned*).
3. **Interpretovatelnost modelů (xai.py):** Vizuální ověření rozhodovacího procesu sítí pomocí metod XAI z knihovny Captum.
4. **Metrické učení (SiameseCNN.py):** Učení příznakových reprezentací (embeddingů) pomocí Siamských sítí s funkcemi ContrastiveLoss a TripletLoss.

## 1. Příprava dat a syntetický inpainting

Cílem první části bylo vytvořit z dostupných snímků buněk dataset pro binární klasifikaci do dvou tříd:
- **Třída 0 (Original):** Původní snímky buněk s přirozenou strukturou periferních mikrotubulových dubletů a centrálního páru.
- **Třída 1 (Inpainted):** Modifikované snímky vzniklé odstraněním mikrotubulů pomocí inpaintingu.

### Postup a parametry
* **Rozdělení datasetu:** Celkem **314 unikátních snímků buněk** bylo rozděleno v poměru **70 : 15 : 15** na:
  * **220 trénovacích** buněk,
  * **47 validačních** buněk,
  * **47 testovacích** buněk.
* **Rozlišení a dávkování:** Všechny snímky jsou škálovány na $\text{256} \times \text{256}$ px a zpracovávány v dávkách batch_size=8.
- **Normalizace:** 
   - Hodnoty pixelů jsou převedeny do plovoucí řádové čárky $[0.0, 1.0]$ a standardizovány pomocí průměrů a 
   - směrodatných odchylek ImageNetu ($\mu = [0.485, 0.456, 0.406]$, $\sigma = [0.229, 0.224, 0.225]$).
- **Trénovací augmentace:** 
   - Náhodné horizontální překlopení ($p = 0.5$) a 
   - náhodné vertikální překlopení ($p = 0.5$).
* **Inpainting:** Z každé zdravé buňky je vytvořen její synteticky poškozený protějšek:
  1. Ze segmentační masky mikrotubulů se náhodně vybere 4 až 9 komponent.
  2. Vybrané masky se morfologicky dilatují (maximálně do násobku 2.5), aby překryly i membránu tubulu.
  3. Oblast je retušována algoritmem `cv2.INPAINT_TELEA` s poloměrem 3.0.


![](/IMGS3/dataset_samples.png)

_Obrázek 1: Ukázka zpracování datasetu – zleva doprava: originální buňka, bodová maska mikrotubulů, inpaintovaný snímek._

---

## 2. Klasifikační modely a analýza výsledků

Byla provedena komparativní analýza dvou odlišných přístupů:
1. Návrh vlastní konvoluční sítě od nuly (Custom CNN).
2. Přenos učení (Transfer Learning) s využitím modelu ResNet18 předtrénovaného na datasetu ImageNet.

### Přehled architektur
1. **CustomCNN:**
   * Architektura složená ze 4 konvolučních bloků DoubleConv s postupným nárůstem kanálů ($32 \rightarrow 64 \rightarrow 128 \rightarrow 256$) a dropout=0.2.
   * Trénována po dobu **15 epoch** s optimalizátorem Adam a rychlostí učení lr=1e-4.
2. **ResNet18 (Fine-tuned):**
   * Předtrénovaná páteřní síť ResNet18, u které byly odemčeny váhy pro doladění snímků.
   * Trénována **6 epoch** s nižší rychlostí učení lr=1e-4
3. **ResNet18 (Frozen):**
   * Konvoluční extraktor příznaků zůstal zmrazen (váhy z ImageNetu), trénovala se pouze poslední vrstva.
   * Trénována **10 epoch** s vyšší rychlostí učení lr=1e-3, protože se optimalizuje pouze malý počet parametrů v poslední vrstvě.

### Naměřené výsledky na testovací sadě

| Model | Epochy | Learning Rate | Accuracy | Precision | Recall | F1-Score |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **CustomCNN** | 15 | $10^{-4}$ | **1.0000** | **1.0000** | **1.0000** | **1.0000** |
| **ResNet18 (fine-tuned)** | 6 | $10^{-4}$ | **1.0000** | **1.0000** | **1.0000** | **1.0000** |
| **ResNet18 (frozen)** | 10 | $10^{-3}$ | **0.9787** | **1.0000** | **0.9574** | **0.9783** |

### Interpretace výsledků
* **CustomCNN a ResNet18 (fine-tuned)** dosáhly 100% úspěšnosti na testovací sadě. Fine-tuned `ResNet18` konvergoval výrazně rychleji (stačilo 6 epoch oproti 15 u `CustomCNN`), protože využil již naučené detektory hran a textur.


* **ResNet18 (frozen)** dosáhl přesnosti **97,87 %** (`Precision = 1.0000`, `Recall = 0.9574`). Nižší *Recall* znamená, že síť několik poškozených (inpaintovaných) buněk chybně označila jako zdravé (FN případy).

![](/IMGS3/models_comparisonFreeze.png)
*Obrázek 2: Trénink modelů ukončený v epoše při accuracy=1*


![](/IMGS3/confusion_matrices.png)

*Obrázek 3: Matice záměn obou modelů na nezávislé validační sadě.*


## 4. Interpretovatelnost modelů – XAI

### Cíl a použité metody
Vysoká přesnost klasifikátorů nezaručuje, že se model rozhoduje na základě chybějících mikrotubulů a nikoliv na základě okrajového šumu. Pomocí knihovny **Captum** byly na prvních 4 validačních vzorcích vyhodnoceny 4 metody:

* **GradCAM:** Hrubá lokalizace aktivací v poslední konvoluční vrstvě.
* **GuidedGradCam:** Kombinace Grad-CAM a řízené zpětné propagace pro jemnější rozlišení hran.
* **Saliency:** Gradient výstupu vůči vstupním pixelům.
* **IntegratedGradients:** Stabilnější atribuce integrující gradienty podél cesty od nulového vstupu k reálnému obrazu.

### Pro ResNet18 frozen
- **GradCAM** zvýrazňuje správně oblast inpaintovaných mikrotubulů, jinak sleduje celou buňku
- **Integrated Gradients** zvýrazňuje jednotlivé mikrotubuly a inpaintované nejsou identifikované a někdy černé a zašuměné
- Z ostatních metod je spíše patrný šum než jakákoliv informace

![](/IMGS3/xai_samples_resnetFreeze.png)
*Obrázek 4.1: XAI analýza pro Frozen ResNet18*

### Pro ResNet18 fine-tuned
- stejné jako frozen
- Jen pro **Guided GradCAM** se tvoří výrazné struktury v místech inpaintovaných mikrotubulů, jinde nevýrazný šum

![](/IMGS3/xai_samples_resnetFine.png)
*Obrázek 4.2: XAI analýza pro fine-tuned ResNet18*

### Pro custom CNN
- **GradCAM, Guided GradCAM, Saliency** ukazuje, že byl důležitý kontrast hran. Pro originály síť sledovala obrys všech tubulů, zatímco u upravených sledovala pouze obrysy inpaintovaných tubulů.
- **Integrated Gradients** - není jasný výsledek

![](/IMGS3/xai_samples_custom.png)

*Obrázek 4.3: XAI analýza pro vlastní konvoluční síť.*

### Pozorování
Vizualizace potvrdily, že u poškozených snímků se nejvyšší aktivace  soustředí přímo do míst uvnitř buňky, kde byly mikrotubuly odstraněny inpaintingem. Zatímco `Saliency` mapy jsou výrazně zašuměné, `GradCAM` a `IntegratedGradients` poskytují čistou a interpretovatelnou lokalizaci defektu.

---

## 5. Učení pomocí Siamských sítí

### Cíl a architektura
Na rozdíl od klasifikace, která přiřazuje pevnou třídu, je cílem Siamské sítě namapovat snímky do vektorového prostoru (embedding_dim=16) tak, aby snímky stejného stavu (zdravý–zdravý nebo poškozený–poškozený) měly malou vzájemnou vzdálenost a snímky opačného stavu velkou vzdálenost.

* **Architektura Siamese Network:** Sdílená konvoluční páteř s aktivacemi LeakyReLU(0.1) (zabraňující problému *dying ReLU* u záporných hodnot) a závěrečnou **L2 normalizací** výstupního vektoru, která promítá všechny embeddingy na jednotkovou hypersféru.
* **Dataset a trénování:** Vygenerováno **1 000 trénovacích** a **300 validačních** párů/tripletů. Trénování běželo **10 epoch** s lr=1e-4.



### Porovnání ztrátových funkcí a výsledky
1. **ContrastiveLoss (margin=1.5):**
   * Pracuje s dvojicemi snímků a penalizuje podobné páry, pokud je jejich vzdálenost větší než 0, a odlišné páry, pokud je jejich vzdálenost menší než práh margin=1.5.
   * **Výsledek:** Model konvergoval velmi stabilně a od **6. epochy** dosahoval na validační sadě **100% přesnosti**.

   ![](/IMGS3/siamese_results.png)

   *Obrázek 5: Průběh trénování siamské sítě (vlevo) a distribuce euklidovských vzdáleností pro pozitivní a negativní validační páry (vpravo).*

   #### Ukázky vyhodnocení ContrastiveLoss

   ![](/IMGS3/siamese_embedding_pca.png)

   *Obrázek 6: 2D PCA projekce naučeného embeddingového prostoru Siamské sítě. Modré body představují originální buňky, oranžové body reprezentují inpaintované buňky.*

   ![](/IMGS3/siamese_pairs_examples.png)

   *Obrázek 7: Vizualizace predikcí Siamské sítě na validačních párech – skutečná relace, odhadnutá vzdálenost v prostoru embeddingů a klasifikace shody.*

2. **TripletLoss (margin=0.5):**
   * Pracuje s trojicemi *(Anchor, Positive, Negative)* a vynucuje, aby vzdálenost k pozitivnímu vzorku byla alespoň o margin=0.5 menší než k negativnímu.
   * **Výsledek:** Model dosáhl validační přesnosti 1.0

   #### Ukázky vyhodnocení TripletLoss

   ![](../IMGS3/siamese_triplet_results.png)

   *Obrázek 8: Průběh trénování siamské sítě (vlevo) a distribuce euklidovských vzdáleností pro pozitivní a negativní validační páry (vpravo).*

   ![](../IMGS3/siamese_triplet_pca.png)

   *Obrázek 9: 2D PCA projekce naučeného embeddingového prostoru Siamské sítě. Modré body představují originální buňky, oranžové body reprezentují inpaintované buňky.*



