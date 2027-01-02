#include "core/me_texts.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace amr {
namespace {
struct Row {
    const char* text[kMeLanguages];  // in the order of MeHudLanguage: FRA INT DEU ESN ITA POL RUS CZE HUN POR
    const char* to_read;
};
constexpr Row kTexts[] = {
    {// Loading
     {"CHARGEMENT...", "LOADING...", "WIRD GELADEN...", "CARGANDO...", "CARICAMENTO...", "WCZYTYWANIE...",
      "ЗАГРУЗКА...", "NAČÍTÁNÍ...", "BETÖLTÉS...", "CARREGANDO..."},
     ""},
    {// Saving
     {"SAUVEGARDE...", "SAVING...", "WIRD GESPEICHERT...", "GUARDANDO...", "SALVATAGGIO...", "ZAPISYWANIE...",
      "СОХРАНЕНИЕ...", "UKLÁDÁNÍ...", "MENTÉS...", "SALVANDO..."},
     ""},
    {// SaveFailed
     {"ECHEC DE LA SAUVEGARDE", "SAVE FAILED", "SPEICHERN FEHLGESCHLAGEN", "ERROR AL GUARDAR",
      "SALVATAGGIO NON RIUSCITO", "BŁĄD ZAPISU", "ОШИБКА СОХРАНЕНИЯ", "ULOŽENÍ SE NEZDAŘILO",
      "A MENTÉS NEM SIKERÜLT", "FALHA AO SALVAR"},
     "CZE HUN"},
    {// WallrunHint
     {"Longez le mur à gauche. Appuyez sur %1, relâchez, puis enchaînez %2 sur la croix directionnelle et %1.",
      "Run alongside the wall on your left. Tap %1, then press %2 on the D-pad and tap %1 again.",
      "Lauf links an der Wand entlang. Drück %1, lass los, drück dann %2 auf den Richtungstasten und noch einmal %1.",
      "Corre junto a la pared de la izquierda. Pulsa %1, suelta, y luego pulsa %2 en los botones de dirección y otra vez %1.",
      "Corri lungo il muro a sinistra. Premi %1, rilascia, poi premi %2 sui tasti direzionali e di nuovo %1.",
      "Biegnij wzdłuż ściany po lewej. Naciśnij %1, puść, potem naciśnij %2 na przyciskach kierunkowych i jeszcze raz %1.",
      "Бегите вдоль стены слева. Нажмите %1, отпустите, затем нажмите %2 на кнопках направлений и снова %1.",
      "Běž podél zdi vlevo. Stiskni %1, pusť, potom stiskni %2 na směrových tlačítkách a znovu %1.",
      "Fuss a bal oldali fal mentén. Nyomd meg: %1, engedd el, majd az iránygombokon: %2, és újra: %1.",
      "Corra ao longo da parede à esquerda. Aperte %1, solte, depois aperte %2 nos botões direcionais e %1 de novo."},
     "DEU ESN ITA POL RUS CZE HUN POR"},
    {// Cross
     {"CROIX", "CROSS", "KREUZ", "EQUIS", "CROCE", "KRZYŻYK", "КРЕСТИК", "KŘÍŽEK", "KERESZT", "XIS"},
     "DEU ITA HUN POR"},
    {// Circle
     {"ROND", "CIRCLE", "KREIS", "CÍRCULO", "CERCHIO", "KÓŁKO", "КРУГ", "KOLEČKO", "KÖR", "CÍRCULO"},
     ""},
    {// Square
     {"CARRE", "SQUARE", "QUADRAT", "CUADRADO", "QUADRATO", "KWADRAT", "КВАДРАТ", "ČTVEREC", "NÉGYZET",
      "QUADRADO"},
     ""},
    {// Triangle
     {"TRIANGLE", "TRIANGLE", "DREIECK", "TRIÁNGULO", "TRIANGOLO", "TRÓJKĄT", "ТРЕУГОЛЬНИК", "TROJÚHELNÍK",
      "HÁROMSZÖG", "TRIÂNGULO"},
     ""},
    {// Up
     {"HAUT", "UP", "OBEN", "ARRIBA", "SU", "GÓRA", "ВВЕРХ", "NAHORU", "FEL", "CIMA"},
     ""},
    {// Left
     {"GAUCHE", "LEFT", "LINKS", "IZQUIERDA", "SINISTRA", "LEWO", "ВЛЕВО", "VLEVO", "BALRA", "ESQUERDA"},
     ""},
    {// Right
     {"DROITE", "RIGHT", "RECHTS", "DERECHA", "DESTRA", "PRAWO", "ВПРАВО", "VPRAVO", "JOBBRA", "DIREITA"},
     ""},
    {// LeftStick
     {"STICK G", "L STICK", "LINKER STICK", "STICK IZQUIERDO", "LEVETTA SINISTRA", "LEWA GAŁKA", "ЛЕВЫЙ СТИК",
      "LEVÁ PÁČKA", "BAL KAR", "ANALÓGICO ESQUERDO"},
     "POL CZE HUN"},
    {// RightStick
     {"STICK D", "R STICK", "RECHTER STICK", "STICK DERECHO", "LEVETTA DESTRA", "PRAWA GAŁKA", "ПРАВЫЙ СТИК",
      "PRAVÁ PÁČKA", "JOBB KAR", "ANALÓGICO DIREITO"},
     "POL CZE HUN"},
    {// NoVoices, above the name of the folder
     {"Les sons du jeu ne sont pas sur la carte mémoire. Dossier manquant :",
      "The sounds of the game are not on the memory card. Missing folder:",
      "Die Sounds des Spiels sind nicht auf der Memory Card. Fehlender Ordner:",
      "Los sonidos del juego no están en la tarjeta de memoria. Falta la carpeta:",
      "I suoni del gioco non sono sulla scheda di memoria. Cartella mancante:",
      "Na karcie pamięci nie ma dźwięków gry. Brakujący folder:",
      "На карте памяти нет звуков игры. Отсутствует папка:",
      "Na paměťové kartě nejsou zvuky hry. Chybějící složka:",
      "A játék hangjai nincsenek a memóriakártyán. Hiányzó mappa:",
      "Os sons do jogo não estão no cartão de memória. Pasta ausente:"},
     "DEU ESN ITA POL RUS CZE HUN POR"},
    {// NoChapter, above the name of the folder or of the map
     {"Ce chapitre n'est pas sur la carte mémoire. Manquant :",
      "This chapter is not on the memory card. Missing:",
      "Dieses Kapitel ist nicht auf der Memory Card. Fehlt:",
      "Este capítulo no está en la tarjeta de memoria. Falta:",
      "Questo capitolo non è sulla scheda di memoria. Manca:",
      "Tego rozdziału nie ma na karcie pamięci. Brakuje:",
      "Этой главы нет на карте памяти. Отсутствует:",
      "Tato kapitola není na paměťové kartě. Chybí:",
      "Ez a fejezet nincs a memóriakártyán. Hiányzik:",
      "Este capítulo não está no cartão de memória. Ausente:"},
     "DEU ESN ITA POL RUS CZE HUN POR"},
    {// OtherChapter, above the name of the folder
     {"Ce chapitre est incomplet ou vient d'une autre version du jeu. À réinstaller :",
      "This chapter is incomplete or from another version of the game. Install again:",
      "Dieses Kapitel ist unvollständig oder aus einer anderen Version des Spiels. Neu installieren:",
      "Este capítulo está incompleto o es de otra versión del juego. Vuelve a instalar:",
      "Questo capitolo è incompleto o di un'altra versione del gioco. Da reinstallare:",
      "Ten rozdział jest niekompletny albo z innej wersji gry. Zainstaluj ponownie:",
      "Эта глава неполная или от другой версии игры. Установите заново:",
      "Tato kapitola je neúplná nebo z jiné verze hry. Nainstalujte znovu:",
      "Ez a fejezet hiányos vagy a játék másik verziójából való. Telepítsd újra:",
      "Este capítulo está incompleto ou é de outra versão do jogo. Reinstalar:"},
     "DEU ESN ITA POL RUS CZE HUN POR"},
    {// MainMenu
     {"Menu principal", "Main menu", "Hauptmenü", "Menú principal", "Menu principale", "Menu główne", "Главное меню",
      "Hlavní menu", "Főmenü", "Menu principal"},
     ""},
    {// ArrowUp
     {"FLÈCHE HAUT", "UP ARROW", "PFEIL OBEN", "FLECHA ARRIBA", "FRECCIA SU", "STRZAŁKA W GÓRĘ", "СТРЕЛКА ВВЕРХ",
      "ŠIPKA NAHORU", "FELFELÉ NYÍL", "SETA PARA CIMA"},
     "POL RUS HUN POR"},
    {// ArrowLeft
     {"FLÈCHE GAUCHE", "LEFT ARROW", "PFEIL LINKS", "FLECHA IZQUIERDA", "FRECCIA SINISTRA", "STRZAŁKA W LEWO",
      "СТРЕЛКА ВЛЕВО", "ŠIPKA DOLEVA", "BALRA NYÍL", "SETA PARA A ESQUERDA"},
     "POL RUS HUN POR"},
    {// ArrowRight
     {"FLÈCHE DROITE", "RIGHT ARROW", "PFEIL RECHTS", "FLECHA DERECHA", "FRECCIA DESTRA", "STRZAŁKA W PRAWO",
      "СТРЕЛКА ВПРАВО", "ŠIPKA DOPRAVA", "JOBBRA NYÍL", "SETA PARA A DIREITA"},
     "POL RUS HUN POR"},
    {{"Nouvelle partie", "New Game", "Neues Spiel", "Nueva partida", "Nuova partita",
      "Nowa gra", "Новая игра", "Nová hra", "Új játék", "Novo jogo"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"Continuer", "Continue", "Fortsetzen", "Continuar", "Continua",
      "Kontynuuj", "Продолжить", "Pokračovat", "Folytatás", "Continuar"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"ÉCHEC DU CHARGEMENT", "CHAPTER LOAD FAILED", "LADEFEHLER", "ERROR AL CARGAR", "CARICAMENTO FALLITO",
      "BŁĄD WCZYTYWANIA", "ОШИБКА ЗАГРУЗКИ", "CHYBA NAČÍTÁNÍ", "BETÖLTÉSI HIBA", "ERRO AO CARREGAR"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"Paramètres Vita", "Vita Settings", "Vita-Einstellungen", "Ajustes de Vita", "Impostazioni Vita",
      "Ustawienia Vita", "Настройки Vita", "Nastavení Vita", "Vita beállítások", "Opções da Vita"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"Mode graphique", "Graphics Mode", "Grafikmodus", "Modo gráfico", "Modalità grafica",
      "Tryb grafiki", "Режим графики", "Grafický režim", "Grafikai mód", "Modo gráfico"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"Langue", "Language", "Sprache", "Idioma", "Lingua",
      "Język", "Язык", "Jazyk", "Nyelv", "Idioma"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"Rechercher des mises à jour", "Check for Updates", "Nach Updates suchen", "Buscar actualizaciones", "Cerca aggiornamenti",
      "Szukaj aktualizacji", "Проверять обновления", "Hledat aktualizace", "Frissítések keresése", "Procurar atualizações"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"Oui", "On", "Ein", "Sí", "Sì",
      "Tak", "Да", "Ano", "Be", "Sim"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"Non", "Off", "Aus", "No", "No",
      "Nie", "Нет", "Ne", "Ki", "Não"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"Retour", "Back", "Zurück", "Volver", "Indietro",
      "Wstecz", "Назад", "Zpět", "Vissza", "Voltar"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"60 FPS (débloqué)", "60 FPS (unlocked)", "60 FPS (unbegrenzt)", "60 FPS (sin límite)", "60 FPS (sbloccati)",
      "60 FPS (bez limitu)", "60 FPS (без лимита)", "60 FPS (bez limitu)", "60 FPS (korlátlan)", "60 FPS (sem limite)"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"Menu principal uniquement", "Main menu only", "Nur im Hauptmenü", "Solo en el menú principal", "Solo nel menu principale",
      "Tylko w menu głównym", "Только в главном меню", "Jen v hlavní nabídce", "Csak a főmenüben", "Só no menu principal"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"Erreur de lecture de la sauvegarde", "Save read error", "Lesefehler beim Spielstand", "Error al leer la partida", "Errore di lettura salvataggio",
      "Błąd odczytu zapisu", "Ошибка чтения сохранения", "Chyba čtení uložené hry", "Mentés olvasási hiba", "Erro ao ler o jogo salvo"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"Réessayer", "Try again", "Erneut versuchen", "Reintentar", "Riprova",
      "Spróbuj ponownie", "Повторить", "Zkusit znovu", "Újra", "Tentar novamente"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"Jouer sans sauvegarder", "Play without saving", "Ohne Speichern spielen", "Jugar sin guardar", "Gioca senza salvare",
      "Graj bez zapisywania", "Играть без сохранения", "Hrát bez ukládání", "Játék mentés nélkül", "Jogar sem salvar"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"Sauvegarde récupérée", "Save recovered", "Spielstand gerettet", "Partida recuperada", "Salvataggio recuperato",
      "Odzyskano zapis", "Сохранение восстановлено", "Hra obnovena", "Mentés helyreállítva", "Jogo recuperado"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"Progression non sauvegardée", "Progress will not be saved", "Fortschritt wird nicht gespeichert", "No se guardará el progreso", "I progressi non verranno salvati",
      "Postępy nie będą zapisywane", "Прогресс не сохраняется", "Postup se neuloží", "A haladás nem lesz mentve", "O progresso não será salvo"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"Options non sauvegardées", "Settings will not be saved", "Optionen werden nicht gespeichert", "No se guardarán los ajustes", "Le opzioni non verranno salvate",
      "Opcje nie będą zapisywane", "Настройки не сохраняются", "Nastavení se neuloží", "A beállítások nem lesznek mentve", "As opções não serão salvas"}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"Aucune sauvegarde. Relancez le jeu.", "Nothing is being saved. Restart the game.", "Speichern aus. Spiel neu starten.", "No se guarda nada. Reinicia el juego.", "Salvataggi disattivati. Riavvia il gioco.",
      "Zapis wyłączony. Uruchom grę ponownie.", "Сохранение отключено. Перезапустите игру.", "Ukládání vypnuto. Spusťte hru znovu.", "Nincs mentés. Indítsd újra a játékot.", "Nada será salvo. Reinicie o jogo."}, "DEU ESN ITA POL RUS CZE HUN POR"},
    {{"Réinitialiser les options", "Reset settings", "Optionen zurücksetzen", "Restablecer ajustes", "Ripristina opzioni",
      "Resetuj opcje", "Сбросить настройки", "Obnovit nastavení", "Beállítások visszaállítása", "Redefinir opções"}, "DEU ESN ITA POL RUS CZE HUN POR"},
};
static_assert(std::size(kTexts) == size_t(MeText::Count));

constexpr uint8_t kLatin[][7] = {
        {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30}, {15,16,16,16,16,16,15},
        {30,17,17,17,17,17,30}, {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
        {15,16,16,19,17,17,15}, {17,17,17,31,17,17,17}, {14,4,4,4,4,4,14},
        {7,2,2,2,2,18,12}, {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
        {17,27,21,21,17,17,17}, {17,25,25,21,19,19,17}, {14,17,17,17,17,17,14},
        {30,17,17,30,16,16,16}, {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
        {15,16,16,14,1,1,30}, {31,4,4,4,4,4,4}, {17,17,17,17,17,17,14},
        {17,17,17,17,17,10,4}, {17,17,17,21,21,27,17}, {17,17,10,4,10,17,17},
        {17,17,10,4,4,4,4}, {31,1,2,4,8,16,31}
};
constexpr uint8_t kDigits[][7] = {
        {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14}, {14,17,1,2,4,8,31},
        {30,1,1,14,1,1,30}, {2,6,10,18,31,2,2}, {31,16,16,30,1,1,30},
        {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8}, {14,17,17,14,17,17,14}, {14,17,17,15,1,1,14}
};
// From U+0410 on: the Latin letter of the same shape, or a star for the next one of kCyrillic. The dash is U+0419.
constexpr char kSameShape[] = "A*B**E***-K*MHO*PCT**X**********";
constexpr uint8_t kCyrillic[][7] = {
        {31,16,16,30,17,17,30}, {31,16,16,16,16,16,16}, {6,10,10,10,10,31,17}, {21,21,21,14,21,21,21},
        {14,17,1,6,1,17,14}, {17,17,19,21,25,17,17}, {7,9,9,9,9,9,17}, {31,17,17,17,17,17,17},
        {17,17,17,15,1,1,14}, {14,21,21,21,14,4,4}, {18,18,18,18,18,31,1}, {17,17,17,15,1,1,1},
        {21,21,21,21,21,21,31}, {21,21,21,21,21,31,1}, {24,8,8,14,9,9,14}, {17,17,17,29,21,21,29},
        {16,16,16,30,17,17,30}, {14,17,1,7,1,17,14}, {18,21,21,29,21,21,18}, {15,17,17,15,5,9,17}
};

enum Mark : uint8_t { None, Grave, Acute, Hat, Dots, Tilde, Caron, Ring, DoubleAcute, Breve, Dot, Hook, Tail, Stroke };
struct Marked {
    char32_t letter;
    char base;
    Mark mark;
};
constexpr Marked kMarked[] = {
    {0xc0, 'A', Grave}, {0xc1, 'A', Acute}, {0xc2, 'A', Hat}, {0xc3, 'A', Tilde}, {0xc4, 'A', Dots}, {0xc5, 'A', Ring},
    {0xc7, 'C', Tail}, {0xc8, 'E', Grave}, {0xc9, 'E', Acute}, {0xca, 'E', Hat}, {0xcb, 'E', Dots},
    {0xcc, 'I', Grave}, {0xcd, 'I', Acute}, {0xce, 'I', Hat}, {0xcf, 'I', Dots}, {0xd1, 'N', Tilde},
    {0xd2, 'O', Grave}, {0xd3, 'O', Acute}, {0xd4, 'O', Hat}, {0xd5, 'O', Tilde}, {0xd6, 'O', Dots},
    {0xd9, 'U', Grave}, {0xda, 'U', Acute}, {0xdb, 'U', Hat}, {0xdc, 'U', Dots}, {0xdd, 'Y', Acute},
    {0x104, 'A', Hook}, {0x106, 'C', Acute}, {0x10c, 'C', Caron}, {0x10e, 'D', Caron}, {0x118, 'E', Hook},
    {0x11a, 'E', Caron}, {0x141, 'L', Stroke}, {0x143, 'N', Acute}, {0x147, 'N', Caron}, {0x150, 'O', DoubleAcute},
    {0x158, 'R', Caron}, {0x15a, 'S', Acute}, {0x160, 'S', Caron}, {0x164, 'T', Caron}, {0x16e, 'U', Ring},
    {0x170, 'U', DoubleAcute}, {0x178, 'Y', Dots}, {0x179, 'Z', Acute}, {0x17b, 'Z', Dot}, {0x17d, 'Z', Caron},
    {0x401, 'E', Dots},
};

void put_mark(MeGlyph& g, Mark mark) {
    const auto above = [&](uint8_t first, uint8_t second) { g[0] = first; g[1] = second; };
    switch (mark) {
        case None: return;
        case Grave: return above(8, 4);
        case Acute: return above(2, 4);
        case Hat: return above(4, 10);
        case Dots: return above(10, 0);
        case Tilde: return above(13, 22);
        case Caron: return above(10, 4);
        case Ring: return above(14, 10);
        case DoubleAcute: return above(5, 10);
        case Breve: return above(17, 14);
        case Dot: return above(4, 0);
        case Hook: g[9] = 3; return;
        case Tail: g[9] = 8; return;
        case Stroke: g[4] |= 4; g[5] |= 8; return;
    }
}

bool shape(char32_t c, MeGlyph& g) {
    const auto rows = [&](const uint8_t (&from)[7]) { std::copy_n(from, 7, g.begin() + 2); };
    g = {};
    if (c >= 'A' && c <= 'Z') return rows(kLatin[c - 'A']), true;
    if (c >= '0' && c <= '9') return rows(kDigits[c - '0']), true;
    for (const auto& one : kMarked) {
        if (one.letter != c) continue;
        rows(kLatin[one.base - 'A']);
        put_mark(g, one.mark);
        return true;
    }
    if (c >= 0x410 && c <= 0x42f) {
        const char same = kSameShape[c - 0x410];
        if (same == '-') return shape(0x418, g), put_mark(g, Breve), true;
        if (same != '*') return rows(kLatin[same - 'A']), true;
        return rows(kCyrillic[std::count(kSameShape, kSameShape + (c - 0x410), '*')]), true;
    }
    switch (c) {
        case ' ': return true;
        case '[': g = {0,0,14,8,8,8,8,8,14}; return true;
        case ']': g = {0,0,14,2,2,2,2,2,14}; return true;
        case '(': g = {0,0,2,4,8,8,8,4,2}; return true;
        case ')': g = {0,0,8,4,2,2,2,4,8}; return true;
        case '<': g = {0,0,0,2,4,8,4,2}; return true;
        case '>': g = {0,0,0,8,4,2,4,8}; return true;
        case '\'': g = {0,0,4,4,8}; return true;
        case '"': g = {0,0,10,10}; return true;
        case '/': g = {0,0,1,1,2,4,8,16,16}; return true;
        case '-': g[5] = 14; return true;
        case '_': g[8] = 31; return true;
        case '+': g = {0,0,0,4,4,31,4,4}; return true;
        case '!': g = {0,0,4,4,4,4,4,0,4}; return true;
        case 0xa1: g = {0,0,4,0,4,4,4,4,4}; return true;
        case '?': g = {0,0,14,17,1,2,4,0,4}; return true;
        case 0xbf: g = {0,0,4,0,4,8,16,17,14}; return true;
        case '.': g[8] = 4; return true;
        case ',': g[8] = 4; g[9] = 8; return true;
        case ':': case ';': g[4] = g[7] = 4; g[8] = c == ';' ? 8 : 0; return true;
        case '%': g = {0,0,25,25,2,4,8,19,19}; return true;
        case '=': g = {0,0,0,0,14,0,14}; return true;
        case 0xb0: g = {0,0,12,18,18,12}; return true;
        case '&': g = {0,0,12,18,20,8,21,18,13}; return true;
        default: return false;
    }
}
}  // namespace

const char* me_text(MeText text, MeHudLanguage language) {
    return kTexts[int(text)].text[int(language) < kMeLanguages ? int(language) : int(MeHudLanguage::INT)];
}
const char* me_text_to_read(MeText text) { return kTexts[int(text)].to_read; }

std::u32string me_letters(const std::string& utf8) {
    std::u32string out;
    for (size_t i = 0; i < utf8.size();) {
        const uint8_t lead = uint8_t(utf8[i++]);
        int n = lead < 128 ? 0 : lead < 194 || lead > 244 ? -1 : lead < 224 ? 1 : lead < 240 ? 2 : 3;
        char32_t c = n > 0 ? lead & (63 >> n) : lead;
        while (n > 0 && i < utf8.size() && (uint8_t(utf8[i]) & 0xc0) == 0x80) {
            c = c * 64 + (uint8_t(utf8[i++]) & 63);
            --n;
        }
        if (n != 0) c = '?';
        if ((c >= 'a' && c <= 'z') || (c >= 0xe0 && c <= 0xfe && c != 0xf7) || (c >= 0x430 && c <= 0x44f)) c -= 32;
        else if (c >= 0x450 && c <= 0x45f) c -= 80;
        else if ((c >= 0x100 && c <= 0x137) || (c >= 0x14a && c <= 0x177)) c &= ~char32_t(1);
        else if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17e)) c -= c % 2 == 0;
        else if (c == 0xff) c = 0x178;
        if (c == 0xa0 || c == 0x202f || c == '\t' || (c >= 0x2000 && c <= 0x200a)) c = ' ';
        if (c == 0xba) c = 0xb0;
        if (c == 0x2019 || c == 0x2018 || c == 0xb4) c = '\'';
        if (c == 0x2013 || c == 0x2014) c = '-';
        if (c == 0xab || c == 0xbb || (c >= 0x201c && c <= 0x201f)) c = '"';
        if (c == 0x152) out += U"OE";
        else if (c == 0xdf) out += U"SS";
        else if (c == 0x2026) out += U"...";
        else if (c != '\r') out += c;
    }
    return out;
}

MeGlyph me_glyph(char32_t letter) {
    MeGlyph g;
    if (!shape(letter, g)) shape('?', g);
    return g;
}
bool me_has_glyph(char32_t letter) {
    MeGlyph g;
    return shape(letter, g);
}

const char* me_loading_banner(MeHudLanguage language) {
    static std::string words[kMeLanguages];
    auto& word = words[int(language) < kMeLanguages ? int(language) : int(MeHudLanguage::INT)];
    if (!word.empty()) return word.c_str();
    for (char32_t c : me_letters(me_text(MeText::Loading, language))) {
        const auto* own = std::find_if(std::begin(kMeBannerLetters), std::end(kMeBannerLetters),
                                       [&](const MeBannerLetter& one) { return one.letter == c; });
        if (own != std::end(kMeBannerLetters)) word += char(own - std::begin(kMeBannerLetters) + 1);
        else if (c >= 0x410 && c <= 0x42f && kSameShape[c - 0x410] >= 'A') word += kSameShape[c - 0x410];
        else word += c < 128 ? char(c) : ' ';
    }
    return word.c_str();
}

}  // namespace amr
