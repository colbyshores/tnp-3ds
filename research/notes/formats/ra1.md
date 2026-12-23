# `.ra1`: exported level text

The way into the level chain. The original writer is `VMDEXP.DLE`, a plug-in for
3ds Max, which cannot be a portable tool. Any modeller or script that writes this
text replaces it: `assettool level IN.RA1 OUT.VBM` does the rest
(`tools/assets/README.md`).

Sources: `DEMO1.RA1`, the only surviving sample (MageSlayer, 803 objects), and the
recovered reader in BSP. "Read" below means read by `assettool`.

## Text

As in `tri-ra.md`. Tokens are separated by blanks, `"` encloses a token with
blanks in it, line ends are CR LF or LF. A file is a list of entities:

```
{
    "key" "value"
{
table NAME ROWS COLUMNS column column ...
 cell cell ...
}
}
```

`ROWS` may be -1. There are no comments and no way to write a `"` inside a value.
Keys and values of actors and polyentities hold at most 31 characters, names of
textures 30. Control characters are refused in both.

## Entities

The first one is the header. `classname` must be `maxexport` and `version` `3`.
The sample also has `numpoly`, `xDelta`, `yDelta` and `zDelta`; nothing reads them.

| classname | meaning |
| --- | --- |
| `world` | fixed geometry |
| `polyentity` | geometry that moves; becomes an actor with the brush attached |
| `actor` | a script service at a place: `actortype` names it, `origin` places it |
| `thing` | with `thingtype` `OMNILIGHT` or `SPOTLIGHT`, a light; anything else is ignored |

All other keys of `actor` and `polyentity` reach the scripts as they are, except
`origin`, `classname`, `cast_shadows` and `rcv_shadows`. To be playable a
level needs an actor whose `actortype` is `startspot`; the compiler does not check.

Keys on `world` and `polyentity`:

| key | default | effect |
| --- | --- | --- |
| `name` | | polyentities with one name are one object |
| `cast_shadows`, `rcv_shadows` | 1 | |
| `lightmap` | 1 | 0 = no light map |
| `transparency` | 0 | sum of 1 and 2 (translucent, two strengths), 4 (color 0 is clear), 8 (no clipping), 16 (no gravity), 32 (blocks monsters), 64 (swimming starts), 128, 256, 512 (damage 1 to 3), 1024 (not drawn) |
| `nodraw` | 0 | as `transparency` 1024 |
| `keep_down_faces` | 0 | keep world faces that look down |
| `type` | | `bsphint` = the faces only guide the tree |

Keys of a light: `origin`, `color` (three numbers, 0 to 1), `intensity` and
`attenuation` (full strength up to the first distance, nothing from the second).
A spot light also has `direction`, `hotspot` and `falloff`, the last two as full
cone angles in degrees, and may have `aspect` with `normal` for a rectangular beam.
A name that starts with `DIM_` puts the light on a dimmer that scripts can turn.

## Geometry

Each `world` or `polyentity` entity has two tables.

`vertices`: `index x y z`. The index runs on through the whole file. One unit is
one texel; z is up.

`faces`, one triangle per row:

| columns | |
| --- | --- |
| `vert0 vert1 vert2` | vertex indices, counter-clockwise from the visible side |
| `nx ny nz` | normal; only compared with the winding |
| `texture` | file name without `.tex`, no blanks; `bsphint` as above |
| `smoothing_group` | bit mask, optional |
| `ambient_r ambient_g ambient_b` | 0 to 1, optional |
| `emmisive` | spelled so by the exporter; not read |
| `u0 v0 u1 v1 u2 v2` | in repeats, v upwards; optional |

Coordinates of polyentities are world coordinates, like all others. Where two
solids meet, let them touch or overlap: the compiler closes gaps up to one unit.

## Example

One floor tile, a lamp and a start. `bsp` accepts it as it stands.

```
{
    "classname" "maxexport"
    "version" "3"
}
{
    "classname" "world"
{
table vertices 4 4 index x y z
 0 -256 -256 0
 1 256 -256 0
 2 256 256 0
 3 -256 256 0
}
{
table faces 2 14 index vert0 vert1 vert2 nx ny nz texture u0 v0 u1 v1 u2 v2
 0 0 1 2 0 0 1 DEFAULT 0 0 8 0 8 8
 1 0 2 3 0 0 1 DEFAULT 0 0 8 8 0 8
}
}
{
    "classname" "thing"
    "thingtype" "OMNILIGHT"
    "origin" "0 0 120"
    "color" "1 1 1"
    "intensity" "0.4"
    "attenuation" "200 500"
}
{
    "classname" "actor"
    "actortype" "startspot"
    "origin" "0 0 0"
}
```
