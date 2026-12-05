; English is default language and can be translated to any
; of the languages listed in the languages section.
; The translations can be added to the CustomMessages section.
; The content of this script will be included by TaskExplorer.iss,
; so please edit with care.


[Languages]

Name: "english";             MessagesFile: "compiler:Default.isl"
Name: "ChineseSimplified";   MessagesFile: "isl\ChineseSimplified.isl"
Name: "ChineseTraditional";  MessagesFile: "isl\ChineseTraditional.isl"
Name: "dutch";               MessagesFile: "compiler:Languages\Dutch.isl"
Name: "french";              MessagesFile: "compiler:Languages\French.isl"
Name: "german";              MessagesFile: "compiler:Languages\German.isl"
Name: "hungarian";           MessagesFile: "compiler:Languages\Hungarian.isl"
Name: "Italian";             MessagesFile: "compiler:Languages\Italian.isl"
Name: "Korean";              MessagesFile: "isl\Korean.isl"
Name: "polish";              MessagesFile: "compiler:Languages\Polish.isl"
Name: "brazilianportuguese"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"
Name: "portuguese";          MessagesFile: "compiler:Languages\Portuguese.isl"
Name: "russian";             MessagesFile: "compiler:Languages\Russian.isl"
Name: "spanish";             MessagesFile: "compiler:Languages\Spanish.isl"
Name: "swedish";             MessagesFile: "isl\Swedish.isl"
Name: "turkish";             MessagesFile: "compiler:Languages\Turkish.isl"
Name: "ukrainian";           MessagesFile: "compiler:Languages\Ukrainian.isl"
Name: "vietnamese";          MessagesFile: "isl\Vietnamese.isl"
;Name: "japanese"; MessagesFile: "compiler:Languages\Japanese.isl"
;Name: "armenian"; MessagesFile: "compiler:Languages\Armenian.isl"
;Name: "bulgarian"; MessagesFile: "compiler:Languages\Bulgarian.isl"
;Name: "catalan"; MessagesFile: "compiler:Languages\Catalan.isl"
;Name: "corsican"; MessagesFile: "compiler:Languages\Corsican.isl"
;Name: "czech"; MessagesFile: "compiler:Languages\Czech.isl"
;Name: "danish"; MessagesFile: "compiler:Languages\Danish.isl"
;Name: "finnish"; MessagesFile: "compiler:Languages\Finnish.isl"
;Name: "hebrew"; MessagesFile: "compiler:Languages\Hebrew.isl"
;Name: "icelandic"; MessagesFile: "compiler:Languages\Icelandic.isl"
;Name: "norwegian"; MessagesFile: "compiler:Languages\Norwegian.isl"
;Name: "slovak"; MessagesFile: "compiler:Languages\Slovak.isl"
;Name: "slovenian"; MessagesFile: "compiler:Languages\Slovenian.isl"



[CustomMessages]

; English
CustomPageLabel1=Select Installation Type
CustomPageLabel2=How should be installed
CustomPageLabel3=Choose the installation mode
CustomPageInstallMode=Install {#MyAppName} on this computer
CustomPageUpgradeMode=Update existing {#MyAppName} installation
CustomPagePortableMode=Extract all files to a directory for portable use
RequiresWin7OrLater={#MyAppName} requires Windows 7 or later.

; Chinese Simplified
ChineseSimplified.CustomPageLabel1=选择安装方式
ChineseSimplified.CustomPageLabel2=应当如何安装
ChineseSimplified.CustomPageLabel3=选择安装模式
ChineseSimplified.CustomPageInstallMode=在这台计算机上安装 {#MyAppName}
ChineseSimplified.CustomPageUpgradeMode=更新当前已安装的 {#MyAppName}
ChineseSimplified.CustomPagePortableMode=提取全部文件到指定目录供便携化使用
ChineseSimplified.RequiresWin7OrLater={#MyAppName} 需要 Windows 7 或更高版本。

; Chinese Traditional
ChineseTraditional.CustomPageLabel1=選擇安裝方式
ChineseTraditional.CustomPageLabel2=應該如何安裝
ChineseTraditional.CustomPageLabel3=選擇安裝模式
ChineseTraditional.CustomPageInstallMode=在這台電腦上安裝 {#MyAppName}
ChineseTraditional.CustomPageUpgradeMode=更新目前已安裝的 {#MyAppName}
ChineseTraditional.CustomPagePortableMode=解壓縮所有檔案到指定目錄供便攜化使用
ChineseTraditional.RequiresWin7OrLater={#MyAppName} 需要 Windows 7 或更高版本。

; Dutch
dutch.CustomPageLabel1=Installatietype selecteren
dutch.CustomPageLabel2=Hoe moet er geïnstalleerd worden
dutch.CustomPageLabel3=Installatiemodus kiezen
dutch.CustomPageInstallMode={#MyAppName} op deze computer installeren
dutch.CustomPageUpgradeMode=Bestaande installatie van {#MyAppName} bijwerken
dutch.CustomPagePortableMode=Alle bestanden naar een map uitpakken voor draagbaar gebruik
dutch.RequiresWin7OrLater={#MyAppName} vereist Windows 7 of later.

; French
french.CustomPageLabel1=Sélectionner le type d'installation
french.CustomPageLabel2=Comment doit-on l'installer ?
french.CustomPageLabel3=Choisir le mode d'installation
french.CustomPageInstallMode=Installer {#MyAppName} sur cet ordinateur
french.CustomPageUpgradeMode=Mettre à jour l'installation de {#MyAppName} existante
french.CustomPagePortableMode=Extraire tous les fichiers dans un répertoire pour une utilisation portable
french.RequiresWin7OrLater={#MyAppName} nécessite Windows 7 ou une version ultérieure.

; German
german.CustomPageLabel1=Wählen Sie die Installationsart aus
german.CustomPageLabel2=Wie soll installiert werden
german.CustomPageLabel3=Wählen Sie die Installationsmethode
german.CustomPageInstallMode=Installiere {#MyAppName} auf diesem Computer
german.CustomPageUpgradeMode=Update der bestehenden {#MyAppName} Installation
german.CustomPagePortableMode=Extrahiere alle Dateien in einen Ordner zur tragbaren Verwendung
german.RequiresWin7OrLater={#MyAppName} benötigt Windows 7 oder neuer.

; Hungarian
hungarian.CustomPageLabel1=Válassza ki a telepítés típusát
hungarian.CustomPageLabel2=Hogyan kell telepíteni?
hungarian.CustomPageLabel3=Válassza ki a telepítési módot
hungarian.CustomPageInstallMode=Telepítse a {#MyAppName} alkalmazást erre a számítógépre
hungarian.CustomPageUpgradeMode=Frissítse a meglévő {#MyAppName} telepítést
hungarian.CustomPagePortableMode=Csomagolja ki az összes fájlt egy könyvtárba hordozható használatra
hungarian.RequiresWin7OrLater={#MyAppName} alkalmazáshoz Windows 7 vagy újabb rendszer szükséges.

; Italian
Italian.CustomPageLabel1=Seleziona tipo di installazione
Italian.CustomPageLabel2=Come dovrebbe essere installato
Italian.CustomPageLabel3=Scegli la modalità di installazione
Italian.CustomPageInstallMode=Installa {#MyAppName} su questo computer
Italian.CustomPageUpgradeMode=Aggiorna l'installazione esistente di {#MyAppName}
Italian.CustomPagePortableMode=Estrai tutti i file in una directory per uso portabile
Italian.RequiresWin7OrLater={#MyAppName} richiede Windows 7 o superiore.
Italian.StartProgram=Esegui {#MyAppName}
Italian.AdditionalIcons=Collegamenti:
Italian.CreateDesktopIcon=Crea collegamento programma sul &desktop
Italian.CreateQuickLaunchIcon=Crea collegamento programma nella &barra 'Avvio veloce'
Italian.AssocFileExtension=&Associa i file con estensione '%2' a '%1'
Italian.AssocingFileExtension=Associazione file con estensione '%2' a '%1'...
Italian.LaunchProgram=Esegui %1...

; Korean
Korean.CustomPageLabel1=설치 유형 선택
Korean.CustomPageLabel2=설치 방법
Korean.CustomPageLabel3=설치 모드 선택
Korean.CustomPageInstallMode=이 컴퓨터에 {#MyAppName} 설치
Korean.CustomPageUpgradeMode=기존 {#MyAppName} 설치 업데이트
Korean.CustomPagePortableMode=휴대용 사용을 위해 모든 파일을 디렉터리에 추출
Korean.RequiresWin7OrLater={#MyAppName}를 사용하려면 Windows 7 이상이 필요합니다.

; Polish
polish.CustomPageLabel1=Wybierz typ instalacji
polish.CustomPageLabel2=Jak należy instalować
polish.CustomPageLabel3=Wybierz tryb instalacji
polish.CustomPageInstallMode=Zainstaluj {#MyAppName} na tym komputerze
polish.CustomPageUpgradeMode=Aktualizacja istniejącej instalacji {#MyAppName}
polish.CustomPagePortableMode=Wypakuj wszystkie pliki do katalogu, aby użyć trybu przenośnego
polish.RequiresWin7OrLater={#MyAppName} wymaga systemu Windows 7 lub nowszego.

; Brazilian Portuguese
brazilianportuguese.CustomPageLabel1=Selecione Tipo de Instalação
brazilianportuguese.CustomPageLabel2=Como deve ser instalado
brazilianportuguese.CustomPageLabel3=Escolha o modo de instalação
brazilianportuguese.CustomPageInstallMode=Instalar {#MyAppName} neste computador
brazilianportuguese.CustomPageUpgradeMode=Atualizar instalação existente do {#MyAppName}
brazilianportuguese.CustomPagePortableMode=Extrair todos os arquivos para um diretório para uso portable
brazilianportuguese.RequiresWin7OrLater={#MyAppName} requer o Windows 7 ou posterior.

; Portuguese
portuguese.CustomPageLabel1=Selecione Tipo de Instalação
portuguese.CustomPageLabel2=Como deve ser instalado
portuguese.CustomPageLabel3=Escolha o modo de instalação
portuguese.CustomPageInstallMode=Instalar {#MyAppName} neste computador
portuguese.CustomPageUpgradeMode=Atualizar instalação existente do {#MyAppName}
portuguese.CustomPagePortableMode=Extrair todos os ficheiro para um diretório para uso portable
portuguese.RequiresWin7OrLater={#MyAppName} requer o Windows 7 ou posterior.

; Russian
russian.CustomPageLabel1=Выберите тип установки
russian.CustomPageLabel2=Как следует установить
russian.CustomPageLabel3=Выберите режим установки
russian.CustomPageInstallMode=Установить {#MyAppName} на этом компьютере
russian.CustomPageUpgradeMode=Обновить существующую установку {#MyAppName}
russian.CustomPagePortableMode=Извлечь все файлы в каталог для портативного использования
russian.RequiresWin7OrLater={#MyAppName} требует Windows 7 или новее.

; Spanish
spanish.CustomPageLabel1=Seleccione el tipo de instalación
spanish.CustomPageLabel2=¿Cómo se debe instalar?
spanish.CustomPageLabel3=Elija el modo de instalación
spanish.CustomPageInstallMode=Instalar {#MyAppName} en esta computadora
spanish.CustomPageUpgradeMode=Actualizar la instalación existente de {#MyAppName}
spanish.CustomPagePortableMode=Extraiga todos los archivos a un directorio para uso portátil
spanish.RequiresWin7OrLater={#MyAppName} requiere Windows 7 o posterior.

; Swedish
swedish.CustomPageLabel1=Välj installationstyp
swedish.CustomPageLabel2=Hur ska installeringen ske
swedish.CustomPageLabel3=Välj installationsläget
swedish.CustomPageInstallMode=Installera {#MyAppName} på denna dator
swedish.CustomPageUpgradeMode=Uppdatera existerande {#MyAppName} installation
swedish.CustomPagePortableMode=Extrahera alla filer till en katalog för portabel användning
swedish.RequiresWin7OrLater={#MyAppName} kräver Windows 7 eller senare.

; Turkish
turkish.CustomPageLabel1=Kurulum Türünü Seçin
turkish.CustomPageLabel2=Nasıl kurulacağını seçin
turkish.CustomPageLabel3=Yükleme modunu seçin
turkish.CustomPageInstallMode={#MyAppName} uygulamasını bu bilgisayara kur
turkish.CustomPageUpgradeMode=Mevcut {#MyAppName} kurulumunu güncelle
turkish.CustomPagePortableMode=Taşınabilir kullanım için tüm dosyaları bir dizine çıkar
turkish.RequiresWin7OrLater={#MyAppName}, Windows 7 veya sonraki bir sürümünü gerektirir.

; Ukrainian
ukrainian.CustomPageLabel1=Оберіть тип встановки
ukrainian.CustomPageLabel2=Як потрібно встановити
ukrainian.CustomPageLabel3=Оберіть режим встановки
ukrainian.CustomPageInstallMode=Встановити {#MyAppName} на цьому пристрої
ukrainian.CustomPageUpgradeMode=Оновити існуючу встановку {#MyAppName}
ukrainian.CustomPagePortableMode=Витягти всі файли у каталог для портативного режиму
ukrainian.RequiresWin7OrLater=Для {#MyAppName} потрібно Windows 7 або новіше.

; Vietnamese
vietnamese.CustomPageLabel1=Chọn loại cài đặt
vietnamese.CustomPageLabel2=Cài đặt như thế nào
vietnamese.CustomPageLabel3=Chọn chế độ cài đặt
vietnamese.CustomPageInstallMode=Cài đặt {#MyAppName} trên máy tính này
vietnamese.CustomPageUpgradeMode=Cập nhật cài đặt hiện có của {#MyAppName}
vietnamese.CustomPagePortableMode=Giải nén tất cả các tệp vào một thư mục để sử dụng di động
vietnamese.RequiresWin7OrLater={#MyAppName} yêu cầu Windows 7 trở lên.

; Japanese
;japanese.CustomPageLabel1=インストールタイプの選択
;japanese.CustomPageLabel2=インストール方法
;japanese.CustomPageLabel3=インストールモードの選択
;japanese.CustomPageInstallMode=このコンピュータに {#MyAppName} をインストール
;japanese.CustomPageUpgradeMode=既存の {#MyAppName} インストールを更新
;japanese.CustomPagePortableMode=すべてのファイルをポータブル用にディレクトリに抽出
;japanese.RequiresWin7OrLater={#MyAppName} には Windows 7 以降が必要です。
