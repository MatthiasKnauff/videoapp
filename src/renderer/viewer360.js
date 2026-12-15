/*
 * 360°-Vorschau: rechnet ein equirektangulares Video per WebGL (Grafikkarte)
 * in einen flachen Bildausschnitt um. Gleiche Winkel-Konvention wie der
 * FFmpeg-Filter v360 beim Export: Schwenk + = nach rechts, Neigung + = nach oben.
 */
(function () {
  'use strict';

  const VS = `
    attribute vec2 p;
    varying vec2 v;
    void main() { v = p; gl_Position = vec4(p, 0.0, 1.0); }`;

  const FS = `
    precision highp float;
    varying vec2 v;
    uniform sampler2D tex;
    uniform float yaw, pitch, roll, tanX, tanY;
    const float PI = 3.141592653589793;
    void main() {
      vec3 d = normalize(vec3(v.x * tanX, v.y * tanY, 1.0));
      // Rollen (um die Blickachse) – gleiche Richtung wie v360 roll
      float cr = cos(roll), sr = sin(roll);
      d = vec3(d.x * cr + d.y * sr, -d.x * sr + d.y * cr, d.z);
      // Neigung (um X-Achse)
      float cp = cos(pitch), sp = sin(pitch);
      d = vec3(d.x, d.y * cp + d.z * sp, -d.y * sp + d.z * cp);
      // Schwenk (um Y-Achse)
      float cy = cos(yaw), sy = sin(yaw);
      d = vec3(d.x * cy + d.z * sy, d.y, -d.x * sy + d.z * cy);
      float lon = atan(d.x, d.z);
      float lat = asin(clamp(d.y, -1.0, 1.0));
      vec2 uv = vec2(0.5 + lon / (2.0 * PI), 0.5 - lat / PI);
      gl_FragColor = texture2D(tex, uv);
    }`;

  function Viewer360(canvas, video) {
    this.canvas = canvas;
    this.video = video;
    this.view = { yaw: 0, pitch: 0, fov: 90 };
    this.active = false;
    const gl = canvas.getContext('webgl', { antialias: false, preserveDrawingBuffer: false });
    this.gl = gl;
    if (!gl) return;
    const sh = (type, src) => {
      const s = gl.createShader(type);
      gl.shaderSource(s, src);
      gl.compileShader(s);
      if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(s));
      return s;
    };
    const prog = gl.createProgram();
    gl.attachShader(prog, sh(gl.VERTEX_SHADER, VS));
    gl.attachShader(prog, sh(gl.FRAGMENT_SHADER, FS));
    gl.linkProgram(prog);
    gl.useProgram(prog);
    this.prog = prog;
    const buf = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, buf);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STATIC_DRAW);
    const loc = gl.getAttribLocation(prog, 'p');
    gl.enableVertexAttribArray(loc);
    gl.vertexAttribPointer(loc, 2, gl.FLOAT, false, 0, 0);
    this.tex = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, this.tex);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGB, 1, 1, 0, gl.RGB, gl.UNSIGNED_BYTE, new Uint8Array([36, 40, 46]));
    this.u = {
      yaw: gl.getUniformLocation(prog, 'yaw'),
      pitch: gl.getUniformLocation(prog, 'pitch'),
      roll: gl.getUniformLocation(prog, 'roll'),
      tanX: gl.getUniformLocation(prog, 'tanX'),
      tanY: gl.getUniformLocation(prog, 'tanY')
    };
    this._loop = this._loop.bind(this);
    requestAnimationFrame(this._loop);
  }

  Viewer360.prototype.setView = function (view) {
    this.view = { yaw: view.yaw || 0, pitch: view.pitch || 0, roll: view.roll || 0, fov: view.fov || 90 };
  };

  Viewer360.prototype._loop = function () {
    requestAnimationFrame(this._loop);
    if (!this.active || !this.gl) return;
    const gl = this.gl;
    const c = this.canvas;
    const dpr = window.devicePixelRatio || 1;
    const w = Math.max(1, Math.round(c.clientWidth * dpr));
    const h = Math.max(1, Math.round(c.clientHeight * dpr));
    if (c.width !== w || c.height !== h) { c.width = w; c.height = h; }
    gl.viewport(0, 0, w, h);
    if (this.video.readyState >= 2) {
      gl.bindTexture(gl.TEXTURE_2D, this.tex);
      try {
        gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGB, gl.RGB, gl.UNSIGNED_BYTE, this.video);
      } catch (_) { /* Video noch nicht bereit */ }
    }
    const hf = (this.view.fov * Math.PI) / 180;
    const tanX = Math.tan(hf / 2);
    const tanY = tanX * (h / w);
    gl.uniform1f(this.u.yaw, (this.view.yaw * Math.PI) / 180);
    gl.uniform1f(this.u.pitch, (this.view.pitch * Math.PI) / 180);
    gl.uniform1f(this.u.roll, ((this.view.roll || 0) * Math.PI) / 180);
    gl.uniform1f(this.u.tanX, tanX);
    gl.uniform1f(this.u.tanY, tanY);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
  };

  window.Viewer360 = Viewer360;
})();
