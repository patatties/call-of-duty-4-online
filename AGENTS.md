# AGENTS.md

## Programmeerregels

Deze regels gelden altijd voor al het werk in dit project.

1. **Rol van de coordinator.** De coordinator ontwikkelt niets zelf en zoekt alleen heel korte, snelle dingen zelf uit. Al het grotere werk gaat naar sub-agents. De coordinator blijft beschikbaar voor communicatie met Peter terwijl de sub-agents het werk uitvoeren.
2. **Passend model per taak.** Gebruik modellen die geschikt zijn voor de taak, binnen de usage limits. Is een taak te pittig, geef hem dan aan een sub-agent met een sterker model.
3. **Versienummer in het main menu.** In elke mod build staat het versienummer van de mod klein ergens in het main menu, zodat troubleshooting en testen makkelijk zijn.
4. **Auto-update.** Mods en exe's die in publieke repo's worden bijgehouden, controleren bij het starten op updates en werken zichzelf bij.
5. **Stateless repacks.** Games die naar één .exe worden gerepackt zijn stateless. Game-instellingen en andere stateful informatie worden opgeslagen in de gebruikersprofielmap onder `Documenten\My Games\`.
6. **Moderne LAN- en Steam-communicatie.** Games worden gemoderniseerd met courante LAN- en Steam-communicatie. De interface past bij hoe het spel altijd al was, maar maakt spelen over internet via Steam makkelijk. Voor games die niet of lastig op Steam te krijgen zijn, of niet Steam-native zijn, gebruik Spacewar (AppID 480). Voeg ook een lobby-browser toe, zodat spelers makkelijk lopende games vinden.
7. **Testruns op de achtergrond.** Testruns die de gebruiker niet betrekken draaien zelfstandig op de achtergrond: zonder geluid en zonder muis of toetsenbord te grabben, zodat de gebruiker ongestoord kan doorwerken op de ontwikkelserver.
8. **Releases via een release-agent.** Releases worden altijd aangemaakt via een losse release-agent.
9. **Werkmap in OneDrive.** Werk in Peters OneDrive ALTIJD vanuit `OneDrive\gamesdev\cod4-online` (op de notebook: `C:\Users\peter\OneDrive\gamesdev\cod4-online`). Daar staan de repo-clone (`src`), `tools`, `release` en de builds. Maak nergens anders in OneDrive bestanden of mappen aan. `OneDrive\games` is alleen voor speelbare releases. Grote spelbestanden (`install`, `iso`, `out`, `patches`) blijven lokaal in `C:\cod4work`, buiten OneDrive, zodat ze niet naar de cloud synchroniseren.
10. **Ontwikkelen op de notebook.** Ontwikkelen en testen gebeurt op de notebook, niet op de Gaming-PC. Schrijf releases niet naar `W:\`; Peter updatet via de auto-update.
11. **Taken uit gamesdev-tracker.** Alle taken staan als issues in de privé repo `patatties/gamesdev-tracker`, met een label per game; dit project heeft label `cod4`. Kijk bij de start van elke sessie naar de open issues met label `cod4` (`gh api "repos/patatties/gamesdev-tracker/issues?labels=cod4&state=open"`) en pak ze op volgens deze regels. Breng het resultaat uit via de release-agent (regel 8). Sluit het issue pas na de release, met een korte uitleg van wat er nu kan, zoals nieuwe opdrachtregel-opties.
12. **Release notes in het Engels.** TwoFly toont de release notes van elke release onder "What's new". Schrijf ze daarom altijd in het Engels en begin met wat er voor de speler veranderd is, onder de kopjes `New`, `Changed` en `Fixed`, met één korte regel per wijziging. Bouwdetails, commit-hashes en installatiestappen komen daarna (kopje `Technical`) of in de README. De tekst moet als platte tekst goed leesbaar zijn: geen afbeeldingen, geen links waar de lezer op moet klikken en geen markdown-opmaak die zonder rendering rommelig oogt.
