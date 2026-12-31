{
  description = "Place Finder: search a map region for a town or landmark, using map files from the OSM registry on Logos";

  inputs = {
    logos-module-builder.url = "github:logos-co/logos-module-builder";
    nixpkgs.follows = "logos-module-builder/nixpkgs";

    # The module this app depends on. The input is named after the module
    # (metadata.json "dependencies": osm) so the builder can find its interface.
    osm.url = "github:aegonmyy/logos-osm";
    osm.inputs.logos-module-builder.follows = "logos-module-builder";
  };

  outputs = inputs@{ logos-module-builder, ... }:
    logos-module-builder.lib.mkLogosQmlModule {
      src = ./.;
      configFile = ./metadata.json;
      flakeInputs = inputs;
    };
}
