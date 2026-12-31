using System.Text.Json.Serialization;

namespace ZNative;

public sealed record Game
{
    public required string Id { get; init; }
    public required string Name { get; init; }
    public required string Source { get; init; }
    public required string Target { get; init; }
    public string WorkingDirectory { get; init; } = "";
    public string? Cover { get; init; }
    public bool Installed { get; init; } = true;

    [JsonIgnore]
    public string Action => Installed ? "Jouer" : "Installer";

    [JsonIgnore]
    public string Initial => Name.Length > 0 ? Name[..1].ToUpperInvariant() : "?";

    [JsonIgnore]
    public bool CanUninstall => Installed && !IsCustom;

    [JsonIgnore]
    public bool IsCustom => Source == Sources.Custom;
}

public static class Sources
{
    public const string All = "Tous les jeux";
    public const string Steam = "Steam";
    public const string Epic = "Epic Games";
    public const string Gog = "GOG";
    public const string Custom = "Ajoutés";
    public static readonly string[] Filters = [All, Steam, Epic, Gog, Custom];
}
