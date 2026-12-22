// PS5Term - the app's colours. GPL-3.0-or-later
#include "app_style.hpp"
namespace term::style
{
Color bg = rgb(10, 15, 23), surface = rgb(17, 24, 35), edge = rgb(34, 47, 62),
      text = rgb(212, 224, 237), muted = rgb(119, 140, 160), cyan = rgb(89, 229, 206),
      blue = rgb(125, 175, 255), selection_bg = rgb(38, 72, 112), hover_bg = rgb(48, 64, 84),
      red = rgb(255, 120, 137), amber = rgb(238, 205, 128);
Color palette[8] = {rgb(119, 140, 160), rgb(255, 120, 137), rgb(89, 229, 206),
                    rgb(238, 205, 128), rgb(125, 175, 255), rgb(199, 153, 245),
                    rgb(89, 229, 206),  rgb(212, 224, 237)};
} // namespace term::style
