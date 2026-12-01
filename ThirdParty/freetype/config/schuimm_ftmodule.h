/*
 * SCHUIMM: FreeType module list (replaces include/freetype/config/ftmodule.h through
 * FT_CONFIG_MODULES_H). Only what the engine needs for TrueType and OpenType fonts (.ttf, .otf
 * with TrueType or CFF outlines, .ttc): the TrueType and CFF drivers, the SFNT container, the
 * PostScript helpers of the CFF driver (psaux: the CFF charstring interpreter; pshinter: its
 * hinter), the anti-aliasing rasteriser, the auto-hinter and PostScript glyph names.
 */
FT_USE_MODULE( FT_Module_Class, autofit_module_class )
FT_USE_MODULE( FT_Driver_ClassRec, tt_driver_class )
FT_USE_MODULE( FT_Driver_ClassRec, cff_driver_class )
FT_USE_MODULE( FT_Module_Class, psaux_module_class )
FT_USE_MODULE( FT_Module_Class, pshinter_module_class )
FT_USE_MODULE( FT_Module_Class, psnames_module_class )
FT_USE_MODULE( FT_Module_Class, sfnt_module_class )
FT_USE_MODULE( FT_Renderer_Class, ft_smooth_renderer_class )
