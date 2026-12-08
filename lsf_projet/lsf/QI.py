#%%
import cv2
import mediapipe as mp
import numpy as np
import joblib
import serial # Permet de communiquer en USB (Série) avec l'ESP32
import time

# ==========================================
# 1. CONFIGURATION DU SYSTÈME
# ==========================================
FICHIER_IA = 'model_lsf_rf_91.pkl'

# Le tableau des 10 mots (l'ordre des mots correspond aux numéros de 0 à 9)
LISTE_DES_MOTS = np.array(['BONJOUR', 'MERCI', 'EAU', 'AIDE', 'MANGER', 'TOILETTES', 'OUI', 'NON', 'MALADE', 'S_IL_VOUS_PLAIT'])

NOMBRE_IMAGES_PAR_GESTE = 30 # L'IA a besoin de 30 images pour analyser le mouvement

# Connexion filaire USB avec l'ESP32
# Note : Change '/dev/ttyUSB0' par '/dev/ttyACM0' si l'IDE Arduino affiche ACM0.
try:
    connexion_usb = serial.Serial('/dev/ttyUSB0', 115200, timeout=1)
    time.sleep(2) # Petite pause nécessaire pour laisser l'ESP32 se réinitialiser
    print("✅ ESP32 détecté et connecté via USB !")
except Exception as e:
    print("⚠️ ESP32 non détecté en USB. Mode PC seul activé.")
    connexion_usb = None

# Chargement du cerveau de l'IA
try:
    intelligence_artificielle = joblib.load(FICHIER_IA)
    print("✅ Modèle IA chargé avec succès !")
except Exception as e:
    print(f"❌ Erreur de chargement de l'IA : {e}")

# Configuration du capteur virtuel de mains (MediaPipe)
config_mediapipe = mp.solutions.hands
outil_dessin = mp.solutions.drawing_utils
detecteur_mains = config_mediapipe.Hands(
    static_image_mode=False,
    max_num_hands=2, # Analyse 2 mains maximum sur l'écran
    min_detection_confidence=0.5,
    min_tracking_confidence=0.5
)

# Allumage de la webcam du PC (0 = caméra par défaut)
camera = cv2.VideoCapture(0)

# Variables de contrôle de l'application
boite_a_images = []             # Liste qui va stocker les 30 images du geste en cours
enregistrement_actif = False    # Devient Vrai quand on appuie sur 'S' pour filmer
texte_a_afficher = "Pret - Appuyez sur 'S'" # Message affiché sur la vidéo
score_de_confiance = 0.0        # Pourcentage de certitude de l'IA (ex: 0.85 pour 85%)

# ==========================================
# 2. BOUCLE VIDÉO EN DIRECT
# ==========================================
while camera.isOpened():
    lecture_reussie, image_brute = camera.read()
    if not lecture_reussie: break

    image_miroir = cv2.flip(image_brute, 1) # Effet miroir pour le confort visuel
    hauteur, largeur, _ = image_miroir.shape

    # Pause de 30ms à chaque image pour la stabilité sous Linux Pop!_OS
    touche_clavier = cv2.waitKey(30) & 0xFF

    # Si l'utilisateur appuie sur 'S', on lance la capture
    if touche_clavier == ord('s') and not enregistrement_actif:
        enregistrement_actif = True
        boite_a_images = []
        texte_a_afficher = "ANALYSE EN COURS..."
    elif touche_clavier == ord('q'): # Si on appuie sur 'Q', on ferme l'application
        break

    # Convertir l'image en RGB pour MediaPipe
    image_rgb = cv2.cvtColor(image_miroir, cv2.COLOR_BGR2RGB)
    resultats_mediapipe = detecteur_mains.process(image_rgb)

    # Création d'une liste vide de 126 zéros (Sécurité si aucune main n'est visible)
    coordonnees_de_l_image = np.zeros(126)

    # Si MediaPipe repère des mains sur l'image
    if resultats_mediapipe.multi_hand_landmarks:
        liste_points_normalises = []

        # On examine les 2 premières mains visibles maximum
        for reperes_main in resultats_mediapipe.multi_hand_landmarks[:2]:

            # --- NORMALISATION GÉOMÉTRIQUE (LE POIGNET) ---
            # Le point numéro 0 est TOUJOURS le poignet. On prend sa position absolue.
            poignet_x = reperes_main.landmark[0].x
            poignet_y = reperes_main.landmark[0].y
            poignet_z = reperes_main.landmark[0].z

            # Pour chacun des 21 points de la main
            for repere_point in reperes_main.landmark:
                # On soustrait la position du poignet pour annuler les mouvements du corps
                liste_points_normalises.extend([
                    repere_point.x - poignet_x,
                    repere_point.y - poignet_y,
                    repere_point.z - poignet_z
                ])

            # Dessiner les lignes ee la main sur la vidéo pour le jury
            outil_dessin.draw_landmarks(image_miroir, reperes_main, config_mediapipe.HAND_CONNECTIONS)

        # On range nos points calculés dans notre tableau de l'image actuelle
        coordonnees_de_l_image[:len(liste_points_normalises)] = liste_points_normalises

    # ==========================================
    # 3. ANALYSE ET PRÉDICTION PAR L'IA
    # ==========================================
    if enregistrement_actif:
        boite_a_images.append(coordonnees_de_l_image) # On empile l'image actuelle dans la boîte

        # Dessin de la barre de progression jaune
        avancement = int((len(boite_a_images) / NOMBRE_IMAGES_PAR_GESTE) * largeur)
        cv2.rectangle(image_miroir, (0, hauteur - 20), (avancement, hauteur), (0, 255, 255), -1)

        # Dès que la boîte contient les 30 images requises
        if len(boite_a_images) == NOMBRE_IMAGES_PAR_GESTE:
            enregistrement_actif = False # Fin de la capture

            # APLATISSEMENT : On transforme la grille de 30x126 en une seule ligne de 3780 chiffres
            donnees_aplaties = np.array(boite_a_images).flatten()

            try:
                # 1. L'IA décide quel est le numéro du mot gagnant (ex: renvoie 0 pour BONJOUR)
                numero_du_mot_gagnant = intelligence_artificielle.predict([donnees_aplaties])[0]

                # 2. L'IA extrait le score de confiance maximum obtenu pour ce mot
                score_de_confiance = np.max(intelligence_artificielle.predict_proba([donnees_aplaties]))

                # 3. FILTRE DE SÉCURITÉ : Si l'IA est sûre d'elle à plus de 40%
                if score_de_confiance >= 0.40:
                    texte_a_afficher = f"{LISTE_DES_MOTS[numero_du_mot_gagnant]} ({int(score_de_confiance * 100)}%)"

                    # TRANSMISSION SÉRIE USB : On envoie l'index sous forme de chaîne de caractères
                    if connexion_usb:
                        donnees_a_envoyer = f"{int(numero_du_mot_gagnant)}\n"
                        connexion_usb.write(donnees_a_envoyer.encode())
                else:
                    # Si l'IA hésite trop, le geste est rejeté
                    texte_a_afficher = "Geste Incertain"
                    if connexion_usb:
                        connexion_usb.write("99\n".encode()) # On transmet le code d'erreur 99 par le câble

                print(f"Transmission USB -> {texte_a_afficher}")

            except Exception as erreur:
                print(f"Erreur de calcul IA : {erreur}")
                texte_a_afficher = "ERREUR PREDICTION"

    # ==========================================
    # 4. INTERFACE VISUELLE (ÉCRAN DU PC)
    # ==========================================
    # Dessin du bandeau noir en haut de la fenêtre
    cv2.rectangle(image_miroir, (0, 0), (largeur, 80), (0, 0, 0), -1)

    if enregistrement_actif:
        cv2.putText(image_miroir, "ENREGISTREMENT...", (10, 30), cv2.FONT_HERSHEY_SIMPLEX, 0.8, (0, 165, 255), 2)
        cv2.putText(image_miroir, f"Images collectees: {len(boite_a_images)}/{NOMBRE_IMAGES_PAR_GESTE}", (10, 65), cv2.FONT_HERSHEY_SIMPLEX, 0.6, (255, 255, 255), 1)
    else:
        cv2.putText(image_miroir, "Pret - Appuyez sur 'S'", (10, 25), cv2.FONT_HERSHEY_SIMPLEX, 0.6, (200, 200, 200), 1)

        # Changement dynamique de la couleur (Vert = Confiance absolue > 80%, Jaune = Confiance moyenne)
        if score_de_confiance > 0.40:
            couleur_texte = (0, 255, 0) if score_de_confiance > 0.8 else (0, 255, 255)
            cv2.putText(image_miroir, texte_a_afficher, (10, 65), cv2.FONT_HERSHEY_SIMPLEX, 1, couleur_texte, 3)

    # Affichage de la fenêtre sur l'écran
    cv2.imshow('Traducteur LSF', image_miroir)

# Fermeture propre de la caméra et de la fenêtre
camera.release()
cv2.destroyAllWindows()

# Nettoyage Linux pour forcer la fermeture de la fenêtre OpenCV
for i in range(10): cv2.waitKey(1)
#%%

#%%
