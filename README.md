# Master Monitor Analog Edition

Plugin VST3 (Windows/macOS) y AU (macOS) de monitorización y masterización, hecho con JUCE 8.

## Compilar en GitHub
Cada push a `main` ejecuta `.github/workflows/build.yml`. Los artefactos aparecen en Actions → ejecución → Artifacts.

## Compilar en local
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build --config Release

En Windows instala antes el paquete NuGet `Microsoft.Web.WebView2` y pasa `-DJUCE_WEBVIEW2_PACKAGE_LOCATION=<carpeta>`.

## Controles
Perillas: arrastrar en vertical (Shift = ajuste fino), rueda del ratón, doble clic = valor inicial.
`Source/UI/index.html` se puede abrir en un navegador para ver la interfaz con datos de ejemplo.

## Licencia
JUCE 8 se usa bajo AGPLv3 o licencia comercial: https://juce.com/get-juce/
