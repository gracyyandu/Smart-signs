/*
  ============================================================================
  AFFICHEUR + LECTEUR DE SON LSF — ESP32
  ============================================================================
  Rôle de ce programme :
  Le PC (via le script Python "prediction_lsf_pc") envoie, par câble USB,
  le numéro du mot reconnu par le modèle Random Forest (un chiffre de 0 à 9,
  ou 99 si le geste est incertain).

  Ce programme ESP32 :
    1. Lit ce numéro sur le port série (celui branché au PC).
    2. Affiche le mot correspondant sur un écran OLED 0.92" (I2C, SSD1306).
    3. Joue le fichier son correspondant depuis une carte SD, via un
       module DFPlayer Mini.

  ============================================================================
  BRANCHEMENTS
  ============================================================================
  Écran OLED 0.92" (I2C, contrôleur SSD1306, résolution 128x64) :
    OLED VCC  -> 3V3
    OLED GND  -> GND
    OLED SDA  -> GPIO 21  (I2C SDA par défaut sur ESP32)
    OLED SCL  -> GPIO 22  (I2C SCL par défaut sur ESP32)

  Module DFPlayer Mini (lecteur MP3 + carte SD) :
    DFPlayer VCC -> 5V   (alimentation en 5V choisie pour avoir assez de
                          puissance/intensité pour l'ampli et le haut-parleur)
    DFPlayer GND -> GND  (commune avec la masse de l'ESP32)
    DFPlayer RX  -> GPIO 17 (TX2 de l'ESP32)  -> connexion directe, pas de
                          diviseur nécessaire dans ce sens (l'ESP32 sort du
                          3.3V, ce qui est reconnu comme un niveau logique
                          haut valide par le DFPlayer). Une résistance série
                          de 1kΩ peut être ajoutée par simple précaution.
    DFPlayer TX  -> [R1 1kOhm] -> noeud -> ESP32 RX2 (GPIO 16)
                                  noeud -> [R2 2kOhm] -> GND
        /!\ OBLIGATOIRE dans ce sens : le DFPlayer envoie du 5V sur sa
        broche TX, et les entrées de l'ESP32 ne tolèrent pas plus de 3.3V.
        Le pont diviseur R1 (1kOhm, en série vers l'ESP32) / R2 (2kOhm,
        vers la masse) ramène le signal a 5V x R2/(R1+R2) = 3.33V, ce qui
        est sans danger pour la broche RX2 de l'ESP32.
    Haut-parleur -> bornes SPK_1 / SPK_2 du DFPlayer

  Carte SD (insérée dans le DFPlayer Mini) :
    Fichiers audio nommés 0001.mp3, 0002.mp3, ... 0010.mp3, placés à la
    racine de la carte, dans l'ordre EXACT de la liste des mots ci-dessous
    (0001.mp3 = BONJOUR, 0002.mp3 = MERCI, etc.)

  Liaison PC <-> ESP32 :
    Câble USB classique. Le PC utilise le port /dev/ttyUSB0 (ou COMx sous
    Windows) déjà relié en interne à la broche Serial (UART0) de l'ESP32 —
    aucun câblage supplémentaire n'est nécessaire pour cette liaison.

  ============================================================================
  BIBLIOTHÈQUES NÉCESSAIRES (à installer via le Gestionnaire de bibliothèques
  de l'IDE Arduino) :
    - Adafruit GFX Library
    - Adafruit SSD1306
    - DFRobotDFPlayerMini
  ============================================================================
*/

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <DFRobotDFPlayerMini.h>

// ----------------------------------------------------------------------------
// 1. CONFIGURATION DE L'ÉCRAN OLED
// ----------------------------------------------------------------------------
// Si votre écran est un 128x32 (certains modèles "0.91 pouce") plutôt qu'un
// 128x64, changez simplement OLED_HAUTEUR ci-dessous.
#define OLED_LARGEUR 128
#define OLED_HAUTEUR 64
#define OLED_RESET   -1     // -1 = l'écran partage la broche reset de l'ESP32
#define ADRESSE_I2C_OLED 0x3C  // Adresse I2C la plus courante pour ce type d'écran

Adafruit_SSD1306 ecran(OLED_LARGEUR, OLED_HAUTEUR, &Wire, OLED_RESET);

// ----------------------------------------------------------------------------
// 2. CONFIGURATION DU DFPLAYER MINI (lecteur de sons sur carte SD)
// ----------------------------------------------------------------------------
// On utilise le deuxième port série matériel de l'ESP32 (Serial2), sur les
// broches 16 (RX) et 17 (TX), pour ne pas interférer avec la liaison USB
// vers le PC (qui utilise Serial / UART0).
#define BROCHE_RX2 16   // relié à la broche TX du DFPlayer
#define BROCHE_TX2 17   // relié à la broche RX du DFPlayer

HardwareSerial liaisonDFPlayer(2);   // Utilise l'UART n°2 de l'ESP32
DFRobotDFPlayerMini lecteurMp3;

// ----------------------------------------------------------------------------
// 3. LISTE DES MOTS RECONNUS
// ----------------------------------------------------------------------------
// Cet ordre doit être EXACTEMENT le même que "LISTE_DES_MOTS" dans le script
// Python, et les fichiers .mp3 sur la carte SD doivent suivre le même ordre
// (0001.mp3 pour l'index 0, 0002.mp3 pour l'index 1, etc.)
const char* LISTE_DES_MOTS[] = {
  "BONJOUR",     // index 0 -> 0001.mp3
  "MERCI",       // index 1 -> 0002.mp3
  "EAU",         // index 2 -> 0003.mp3
  "AIDE",        // index 3 -> 0004.mp3
  "MANGER",      // index 4 -> 0005.mp3
  "TOILETTES",   // index 5 -> 0006.mp3
  "OUI",         // index 6 -> 0007.mp3
  "NON",         // index 7 -> 0008.mp3
  "MALADE",      // index 8 -> 0009.mp3
  "S_IL_VOUS_PLAIT" // index 9 -> 0010.mp3
};
const int NOMBRE_DE_MOTS = 10;
const int CODE_GESTE_INCERTAIN = 99;  // Valeur envoyée par le PC si l'IA hésite

// ----------------------------------------------------------------------------
// SETUP : s'exécute une seule fois au démarrage de l'ESP32
// ----------------------------------------------------------------------------
void setup() {

  // --- Liaison série avec le PC (celle qui reçoit les prédictions) ---
  Serial.begin(115200);

  // --- Initialisation de l'écran OLED ---
  if (!ecran.begin(SSD1306_SWITCHCAPVCC, ADRESSE_I2C_OLED)) {
    // Si l'écran ne répond pas, on le signale sur le port série pour le
    // débogage, mais on laisse le programme continuer (le son peut quand
    // même fonctionner sans écran).
    Serial.println(F("Erreur : ecran OLED non detecte !"));
  } else {
    afficherMessage("Pret...", "En attente du PC");
  }

  // --- Initialisation du DFPlayer Mini ---
  // Le DFPlayer communique en 9600 bauds (valeur fixe imposée par le module).
  liaisonDFPlayer.begin(9600, SERIAL_8N1, BROCHE_RX2, BROCHE_TX2);

  if (!lecteurMp3.begin(liaisonDFPlayer)) {
    Serial.println(F("Erreur : DFPlayer Mini non detecte ! Verifiez la carte SD et le cablage."));
  } else {
    Serial.println(F("DFPlayer Mini pret."));
    lecteurMp3.volume(22);   // Volume de 0 (muet) a 30 (maximum) ; a ajuster selon le haut-parleur
  }
}

// ----------------------------------------------------------------------------
// LOOP : s'exécute en boucle continue
// ----------------------------------------------------------------------------
void loop() {

  // On ne fait quelque chose que si le PC a envoyé une nouvelle donnée
  if (Serial.available() > 0) {

    // Le PC envoie un texte se terminant par un retour à la ligne ('\n'),
    // par exemple "3\n" pour le mot AIDE, ou "99\n" pour un geste incertain.
    String ligneRecue = Serial.readStringUntil('\n');
    ligneRecue.trim();  // on enlève les espaces ou retours chariot superflus

    // On vérifie que ce qu'on a reçu est bien un nombre avant de le convertir
    if (ligneRecue.length() > 0 && estUnNombre(ligneRecue)) {
      int numeroDuMot = ligneRecue.toInt();
      traiterNumeroRecu(numeroDuMot);
    }
  }
}

// ----------------------------------------------------------------------------
// Traite un numéro reçu du PC : affichage + son
// ----------------------------------------------------------------------------
void traiterNumeroRecu(int numeroDuMot) {

  if (numeroDuMot == CODE_GESTE_INCERTAIN) {
    // Cas où l'IA n'était pas assez sûre d'elle (score de confiance < 40%)
    Serial.println(F("Geste incertain recu."));
    afficherMessage("Geste incertain", "Reessayez le signe");
    // On ne joue pas de son dans ce cas, pour ne pas jouer un mot au hasard.
    return;
  }

  if (numeroDuMot < 0 || numeroDuMot >= NOMBRE_DE_MOTS) {
    // Sécurité : numéro reçu invalide (erreur de transmission, etc.)
    Serial.print(F("Numero recu invalide : "));
    Serial.println(numeroDuMot);
    return;
  }

  // Numéro valide : on récupère le mot correspondant
  const char* motReconnu = LISTE_DES_MOTS[numeroDuMot];

  Serial.print(F("Mot recu : "));
  Serial.println(motReconnu);

  // 1. Affichage du mot sur l'écran OLED
  afficherMessage("Mot reconnu :", motReconnu);

  // 2. Lecture du fichier son correspondant sur la carte SD
  //    Les fichiers doivent être nommés 0001.mp3, 0002.mp3, ... a la racine
  //    de la carte SD. lecteurMp3.play(1) joue 0001.mp3, donc on ajoute 1
  //    au numero recu (qui commence a 0).
  lecteurMp3.play(numeroDuMot + 1);
}

// ----------------------------------------------------------------------------
// Affiche deux lignes de texte sur l'écran OLED (une "étiquette" + une valeur)
// ----------------------------------------------------------------------------
void afficherMessage(const char* etiquette, const char* valeur) {
  ecran.clearDisplay();          // On efface ce qu'il y avait avant
  ecran.setTextColor(SSD1306_WHITE);

  // Première ligne : petit texte d'introduction
  ecran.setTextSize(1);
  ecran.setCursor(0, 0);
  ecran.println(etiquette);

  // Deuxième ligne : le mot reconnu, en plus grand pour bien le voir
  ecran.setTextSize(2);
  ecran.setCursor(0, 20);
  ecran.println(valeur);

  ecran.display();               // On envoie le contenu à l'écran
}

// ----------------------------------------------------------------------------
// Petite fonction utilitaire : vérifie qu'un texte ne contient que des
// chiffres (et éventuellement un signe négatif), avant de le convertir
// avec toInt().
// ----------------------------------------------------------------------------
bool estUnNombre(String texte) {
  for (unsigned int i = 0; i < texte.length(); i++) {
    char caractere = texte[i];
    bool estChiffre = isDigit(caractere);
    bool estSigneNegatifEnPremierePosition = (caractere == '-' && i == 0);
    if (!estChiffre && !estSigneNegatifEnPremierePosition) {
      return false;
    }
  }
  return true;
}
