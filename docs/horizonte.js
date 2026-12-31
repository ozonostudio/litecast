"use strict";
// Paisaje de LiteCast. La escena tiene 320 píxeles de alto y se adapta al ancho de la pantalla.
// Se dibuja una sola vez, salvo al cambiar de tamaño o de tema.
(function () {
  var canvas = document.querySelector('canvas');
  var c = canvas.getContext('2d');
  if (!c)
    return;
  var theme = window.matchMedia && window.matchMedia('(prefers-color-scheme: dark)');
  function draw() {
    var H = 320, W = Math.round(H * canvas.clientWidth / canvas.clientHeight);
    canvas.width = W;
    canvas.height = H;
    var night = theme && theme.matches;
    var sx = Math.round(W * .682), sy = 215, horizon = 236;
    var seed = 9436;

    // La misma semilla mantiene fijas las estrellas y los árboles.
    function random() {
      seed = seed * 16807 % 2147483647;
      return seed / 2147483647;
    }
    function rect(x, y, w, h, color) { c.fillStyle = color; c.fillRect(Math.round(x), Math.round(y), Math.round(w), Math.round(h)); }
    function disk(x, y, r, color) {
      for (var j = -r; j <= r; j++) {
        var d = Math.floor(Math.sqrt(r * r - j * j));
        rect(x - d, y + j, 2 * d + 1, 1, color);
      }
    }
    function fade(y, h, colors) {
      var g = c.createLinearGradient(0, y, 0, y + h);
      colors.forEach(function (stop) { g.addColorStop(stop[0], stop[1]); });
      rect(0, y, W, h, g);
    }

    // Cielo y nubes
    fade(0, horizon, night ? [[0, '#10102d'], [.42, '#252453'], [.65, '#4c448b'], [.8, '#8762b1'], [.94, '#fa929b'], [1, '#ffc794']] : [[0, '#211e55'], [.44, '#51438f'], [.64, '#9665b0'], [.77, '#e583a3'], [.93, '#ffbd86'], [1, '#ffdf99']]);
    var glow = c.createRadialGradient(sx, sy, 2, sx, sy, 92);
    glow.addColorStop(0, night ? 'rgba(250,244,255,0.69)' : 'rgba(255,235,157,0.79)');
    glow.addColorStop(.32, night ? 'rgba(239,201,255,0.21)' : 'rgba(255,185,107,0.40)');
    glow.addColorStop(1, 'rgba(255,173,105,0.00)');
    rect(0, 0, W, horizon, glow);
    for (var i = 0; i < W * .52; i++) {
      var x = random() * W, y = random() * 182;
      if (y > 53 && x > W * .15 && x < W * .85)
        continue;
      rect(x, y, 1, 1, ['rgba(190,171,244,0.54)', 'rgba(212,203,244,0.34)', '#fff5dc', 'rgba(255,209,216,0.60)'][i % 4]);
    }
    function star(x, y, a) { rect(x - a, y, a * 2 + 1, 1, 'rgba(255,220,228,0.54)'); rect(x, y - a, 1, a * 2 + 1, 'rgba(255,220,228,0.54)'); rect(x, y, 1, 1, '#fff6d7'); }
    [[.17, 77, 2], [.32, 31, 1], [.72, 47, 2], [.87, 99, 1], [.945, 137, 2], [.066, 119, 1], [.57, 17, 1]].forEach(function (point) { star(W * point[0], point[1], point[2]); });
    for (var j = 0; j < 13; j++)
      rect(.799 * W + j * 2, 59 - j, 2, 1, 'rgba(255,238,231,' + (.9 - j * .065) + ')');
    function cloud(cx, y, len, tall) {
      var bands = [[.04, .21, .24], [.26, .27, .64], [.43, .2, 1], [.59, .18, .88], [.76, .2, .42], [.9, .12, .13]];
      var edge = night ? '#cb86bd' : '#ffb6b0', shade = night ? '#77549e' : '#bb70a7';
      for (var i = 0; i < len; i += 2) {
        var h = 0;
        for (var j = 0; j < bands.length; j++) {
          var band = bands[j], dx = (i / len - band[0]) / band[1];
          h = Math.max(h, band[2] * Math.sqrt(Math.max(0, 1 - dx * dx)));
        }
        var top = Math.round(tall * h * .5) * 2;
        if (!top)
          continue;
        rect(cx + i, y - top, 2, top, shade);
        rect(cx + i, y - top, 2, Math.min(2, top), edge);
        if (top > 5)
          rect(cx + i, y - 2, 2, 2, night ? '#915fa9' : '#d781a9');
      }
      rect(cx - 7, y + 2, len * .65, 1, shade);
      rect(cx + len * .4, y + 4, len * .69, 1, edge);
    }
    cloud(-W * .16, 159, W * .34, 24);
    cloud(W * .82, 152, W * .37, 19);
    cloud(W * -.025, 191, W * .36, 17);
    cloud(W * .78, 191, W * .26, 13);
    for (var j = 0; j < 39; j++) {
      var y = 180 + random() * 49;
      rect(random() * W, y, random() * 31 + 3, 1, night ? 'rgba(255,196,216,0.23)' : 'rgba(255,224,176,0.33)');
    }
    // Deja el cielo visible en la parte oscura de la luna.
    if (night) {
      for (var dy = -20; dy <= 20; dy++) {
        var half = Math.floor(Math.sqrt(400 - dy * dy));
        for (var dx = -half; dx <= half; dx++) {
          if ((dx - 8) * (dx - 8) + (dy + 7) * (dy + 7) > 256)
            rect(sx + dx, sy + dy, 1, 1, '#fff2f9');
        }
      }
    } else disk(sx, sy, 20, '#fff1ad');
    for (var i = 0; i < 4; i++)
      rect(sx - 25 + i * 3, sy + 7 + i * 4, 47 - i * 2, 1, night ? '#da8eae' : '#ffc184');

    // Cordillera, agua y reflejos
    var dark = '#12132c', land = night ? '#27224c' : '#373060';
    function mountain(points, base, color, shine) {
      for (var j = 1; j < points.length; j++) {
        var x0 = points[j - 1][0] * W, x1 = points[j][0] * W;
        for (var x = Math.floor(x0); x < x1; x++) {
          var h = (points[j][1] - points[j - 1][1]) * (x - x0) / (x1 - x0) + points[j - 1][1];
          var y = Math.round((h + Math.sin(x * .43) * 1.4 + Math.sin(x * .13) * 1.5 + random()) / 2) * 2;
          rect(x, y, 1, base - y, color);
          if (shine && ((h > points[j - 1][1]) === (x < sx)))
            rect(x, y, 1, Math.min(base - y, Math.floor(random() * 3) + 1), shine);
        }
      }
    }
    mountain([[0, 190], [.13, 198], [.24, 182], [.36, 213], [.43, 201], [.55, 224], [.61, 220], [.69, 236], [.78, 217], [.84, 201], [.9, 208], [1, 172]], horizon, night ? '#734f88' : '#bc6692', night ? '#b875a0' : '#f78e8d');
    mountain([[0, 178], [.16, 215], [.235, 208], [.29, 220], [.38, 214], [.5, 229], [.53, 226], [.64, 236], [.74, 235], [.85, 217], [.89, 219], [1, 190]], horizon, night ? '#46366e' : '#815088', 'rgba(239,138,138,0.40)');
    fade(horizon, H - horizon, [[0, night ? '#ee9daa' : '#ffc891'], [.09, night ? '#a26aac' : '#fa8f93'], [.28, night ? '#694b92' : '#a362a2'], [.58, '#483873'], [1, '#1b1943']]);
    for (var i = 0; i < W * .65; i++) {
      var x = random() * W, y = horizon + random() * 50;
      rect(x, y, random() * 13 + 1, 1, i % 2 ? 'rgba(255,194,183,0.25)' : 'rgba(80,57,117,0.27)');
    }
    for (var i = 0; i < 67; i++) {
      var y = random() * 54, dx = (random() - .5) * (37 + y * .6);
      rect(sx + dx - 5, horizon + y, 2 + random() * 11, 1, y > 31 ? 'rgba(255,163,150,0.68)' : i % 4 ? 'rgba(255,225,170,0.79)' : '#fff6c4');
    }

    // Bosque y faro
    function fir(x, ground, h, shade, light) {
      x = Math.round(x);
      ground = Math.round(ground);
      h = Math.round(h);
      rect(x - 1, ground - h, 2, h, shade);
      for (var j = 2; j < h * .92; j++) {
        var r = Math.floor((j * .19 + 1) * (1 - ((h - j) % (h * .18)) / (h * .32)));
        rect(x - r, ground - h + j, 2 * r + 1, 1, shade);
        if (light && j > 6 && random() > .53)
          rect(x + (x < sx ? r : -r), ground - h + j, 1, 1, light);
      }
    }
    function island(side, fraction, low, peak, color, edge) {
      var span = W * fraction;
      for (var j = 0; j < span; j++) {
        var k = 1 - j / span, x = side ? W - 1 - j : j;
        var y = Math.round(low - peak * k * (.88 + .14 * Math.sin(.11 * j) + .07 * Math.sin(.33 * j)));
        rect(x, y, 1, low - y + 1, color);
        if (j % 3 === 0)
          fir(x, y + 1, 2 + random() * peak * k * .77, color, edge);
        if (random() < .4)
          rect(x, low + 2 + random() * k * 12, random() * 8 + 1, 1, color);
      }
    }
    island(0, .456, 242, 32, land, '#b3648d');
    island(1, .255, 246, 38, land, '#aa6285');
    island(0, .235, 255, 29, '#201e46', '#514079');
    island(1, .18, 259, 25, '#201e46', '#514079');
    var tower = Math.round(W * .854), ty = 223;
    rect(tower - 3, ty, 7, 16, '#25204b');
    rect(tower - 2, ty - 4, 5, 5, '#ffdaa2');
    rect(tower - 4, ty - 5, 9, 2, '#241e48');
    rect(tower - 2, ty - 7, 5, 2, '#241e48');
    rect(tower, ty - 9, 1, 2, '#241e48');
    rect(tower - 1, ty + 6, 1, 2, '#ffb399');
    for (var i = 0; i < 16; i++)
      rect(tower - i * 2 - 3, ty - 3 - Math.floor(i / 4), 2, 1 + Math.floor(i / 4), 'rgba(255,231,167,' + (.6 - i * .036) + ')');
    [[.52, 203], [.47, 197], [.57, 193]].forEach(function (bird) {
      var x = bird[0], y = bird[1];
      rect(x * W, y, 2, 1, '#603a70');
      rect(x * W + 2, y + 1, 2, 1, '#603a70');
      rect(x * W + 4, y, 2, 1, '#603a70');
    });

    // Orilla, robot y luciérnagas
    function ground(x) { return Math.round(284 - 18 * Math.pow(Math.abs(x / W - .5) * 2, 2) - 6 * Math.sin(x / W * 6 + .8) - 2 * Math.sin(x * .08)); }
    for (var x = 0; x < W; x++) {
      var y = ground(x);
      rect(x, y, 1, H - y, dark);
      if (random() < .7)
        rect(x, y - random() * 5, 1, 6, dark);
      if (random() < .29)
        rect(x, y - 1, 2, 1, '#604077');
    }
    [[.01, 99], [.074, 61], [.105, 38], [.911, 55], [.963, 81], [.996, 106]].forEach(function (tree) {
      var x = W * tree[0];
      fir(x, ground(x) + 5, tree[1], dark, '#45325a');
    });
    var ax = Math.round(W * .23), ay = ground(ax);
    rect(ax - 23, ay - 3, 49, 10, dark);
    rect(ax - 16, ay - 5, 35, 3, '#39294c');
    rect(ax - 12, ay - 5, 26, 1, '#ffa588');
    for (var i = 0; i < 75; i++) {
      var x = random() * W;
      if (Math.abs(x - ax) < 19)
        continue;
      if (x > W * .35 && x < W * .72)
        continue;
      rect(x, ground(x) + random() * 17, 1 + random() * 2, 1, random() > .4 ? '#302452' : '#614471');
    }
    function robot() {
      var bot = [
        '         pp           ',
        '        phwp          ',
        '         pp           ',
        '         pp           ',
        '     pppppppppppp     ',
        '    phhhhhhhhhhhhp    ',
        '   phrrrrrrrrrrrwhp   ',
        '   phrrpppppppppphp   ',
        '  pprrpnbbbbbbbbnppp  ',
        '  poprpbbbcbbbcbbpop  ',
        '  poprpbbbcbbbcbbpop  ',
        '  poprpbbbcbbbcbbpop  ',
        '  pprrpnbbbbbbbbnppp  ',
        '   porropppppppporp   ',
        '    poooooooooooop    ',
        '     pppppppppppp     ',
        '    pnnprwwwwrppnp    ',
        '   phhprrhhrrrhpphp   ',
        '   prrpowwrrrropprp   ',
        '   pooppnnpppnnppop   ',
        '    pppgggpppgggpp    ',
        '      pnnnpppnnnp     ',
        '      ppppppppppp     '
      ];
      var colors = { p: '#15132c', n: '#333054', b: '#181938', h: '#ffa997', w: '#fff5c4', r: '#ff5265', o: '#a33158', g: '#737099', c: '#83f9ff' };
      bot.forEach(function (row, i) {
        for (var j = 0; j < row.length; j++) {
          var color = colors[row.charAt(j)];
          if (color)
            rect(ax + j - 11, ay - 28 + i, 1, 1, color);
        }
      });
      for (var b = 0; b < 2; b++)
        for (var j = 0; j < 6; j++) {
          rect(ax + 4 + b * 3 + j, ay - 30 - b * 3 + Math.floor(j * j / 10), 1, 1, '#fff5be');
          rect(ax + 9 + b * 3, ay - 27 - b * 3 + j * .5, 1, 1, '#fff5be');
        }
    }
    robot();
    for (var j = 0; j < 26; j++) {
      var x = random() * W;
      if (x > W * .34 && x < W * .8 || Math.abs(x - ax) < 15)
        continue;
      var y = ground(x) - random() * 25;
      disk(x, y, 2, 'rgba(255,166,92,0.13)');
      rect(x, y, 1, 1, '#ffda78');
    }
  }
  var pending;
  window.addEventListener('resize', function () {
    clearTimeout(pending);
    pending = setTimeout(draw, 80);
  });
  if (theme && theme.addEventListener)
    theme.addEventListener('change', draw);
  else if (theme && theme.addListener)
    theme.addListener(draw);
  draw();
})();
