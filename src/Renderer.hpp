#pragma once
#include <GL/glew.h>
#include <glm/gtc/type_ptr.hpp>
#include <cstdio>
#include <algorithm>
#include <unordered_map>
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#include "Scene.hpp"
#include "Mesh.hpp"
#include "Rooms.hpp"

struct Renderer {
    GLuint prog = 0, depthProg = 0;
    // Динамические тени: карта глубины солнца и две кубические карты для ближайших ламп (пересчитываются каждый кадр)
    GLuint sunFbo = 0, sunTex = 0, pFbo = 0, pCube[4] = {0, 0, 0, 0}; int sunRes = 0; static constexpr int pRes = 512;
    struct GLMesh { GLuint vao = 0, vbo = 0; int verts = 0; };
    std::unordered_map<size_t, GLMesh> roomGL; uint64_t roomGLVer = 0;     // GPU-буферы геометрии комнат (пересоздаются при смене версии)
    std::unordered_map<std::string, GLMesh> meshes;   // GPU-буферы процедурных мешей по ключу формы
    std::unordered_map<std::string, GLuint> cache;  // путь -> текстура OpenGL
    std::unordered_map<GLuint, std::unordered_map<std::string, GLint>> uniformCache; // program -> uniform name -> location

    GLint uniform(GLuint program, const char* name) {
        auto& uniforms = uniformCache[program];
        auto it = uniforms.find(name);
        if (it != uniforms.end()) return it->second;
        GLint location = glGetUniformLocation(program, name);
        uniforms.emplace(name, location);
        return location;
    }

    static GLuint compile(GLenum type, const char* src) {
        GLuint s = glCreateShader(type); glShaderSource(s, 1, &src, nullptr); glCompileShader(s);
        GLint ok; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) { char log[1024]; glGetShaderInfoLog(s, 1024, nullptr, log); std::fprintf(stderr, "[gl] %s\n", log); }
        return s;
    }

    // Загрузка текстуры с кэшем. Если файл не найден — розово-чёрная «шахматка», чтобы ошибка была видна.
    GLuint texture(const std::string& path) {
        auto it = cache.find(path); if (it != cache.end()) return it->second;
        int w = 0, h = 0, n = 0; unsigned char* d = nullptr;
        { std::string bytes; if (vfs::read(path, bytes)) d = stbi_load_from_memory((const stbi_uc*)bytes.data(), (int)bytes.size(), &w, &h, &n, 4); }   // с диска или из архива
        std::vector<unsigned char> chk;
        if (!d) {
            std::fprintf(stderr, "[tex] cannot load %s\n", path.c_str());
            w = h = 8; chk.resize(8 * 8 * 4);
            for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) {
                bool m = ((x / 4) + (y / 4)) % 2; unsigned char* p = &chk[(y * 8 + x) * 4];
                p[0] = m ? 255 : 30; p[1] = m ? 0 : 30; p[2] = m ? 255 : 30; p[3] = 255;
            }
        }
        GLuint t; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, d ? (void*)d : (void*)chk.data());
        if (d) stbi_image_free(d);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glGenerateMipmap(GL_TEXTURE_2D);
        cache[path] = t; return t;
    }
    GLMesh& gl(const MeshData& md) {
        auto it = meshes.find(md.key); if (it != meshes.end()) return it->second;
        GLMesh g; g.verts = (int)md.v.size() / 8;
        glGenVertexArrays(1, &g.vao); glGenBuffers(1, &g.vbo); glBindVertexArray(g.vao); glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
        glBufferData(GL_ARRAY_BUFFER, md.v.size() * sizeof(float), md.v.data(), GL_STATIC_DRAW);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 32, (void*)0);  glEnableVertexAttribArray(0);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 32, (void*)12); glEnableVertexAttribArray(1);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 32, (void*)24); glEnableVertexAttribArray(2);
        return meshes[md.key] = g;
    }
    GLMesh& roomMesh(const RoomData& rd, size_t i) {
        if (roomGLVer != rd.version) { for (auto& [k, g] : roomGL) { glDeleteBuffers(1, &g.vbo); glDeleteVertexArrays(1, &g.vao); } roomGL.clear(); roomGLVer = rd.version; }
        auto it = roomGL.find(i); if (it != roomGL.end()) return it->second;
        const RoomBucket& b = rd.buckets[i]; GLMesh g; g.verts = (int)b.v.size() / 8;
        glGenVertexArrays(1, &g.vao); glGenBuffers(1, &g.vbo); glBindVertexArray(g.vao); glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
        glBufferData(GL_ARRAY_BUFFER, b.v.size() * sizeof(float), b.v.data(), GL_STATIC_DRAW);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 32, (void*)0);  glEnableVertexAttribArray(0);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 32, (void*)12); glEnableVertexAttribArray(1);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 32, (void*)24); glEnableVertexAttribArray(2);
        return roomGL[i] = g;
    }
    void reload(const std::string& path) { auto it = cache.find(path); if (it != cache.end()) { glDeleteTextures(1, &it->second); cache.erase(it); } }

    // Создаёт/пересоздаёт карты теней нужного разрешения
    void ensureShadowMaps(int res) {
        if (!pFbo) {
            glGenFramebuffers(1, &pFbo); glGenTextures(4, pCube);
            for (int k = 0; k < 4; k++) {
                glBindTexture(GL_TEXTURE_CUBE_MAP, pCube[k]);
                for (int f = 0; f < 6; f++) glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, 0, GL_DEPTH_COMPONENT24, pRes, pRes, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
                glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE); glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
            }
            glBindFramebuffer(GL_FRAMEBUFFER, pFbo); glDrawBuffer(GL_NONE); glReadBuffer(GL_NONE);
        }
        if (res != sunRes) {
            if (sunTex) glDeleteTextures(1, &sunTex);
            glGenTextures(1, &sunTex); glBindTexture(GL_TEXTURE_2D, sunTex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, res, res, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
            float border[4] = {1, 1, 1, 1}; glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, border);   // за пределами карты — свет
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
            if (!sunFbo) glGenFramebuffers(1, &sunFbo);
            glBindFramebuffer(GL_FRAMEBUFFER, sunFbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, sunTex, 0);
            glDrawBuffer(GL_NONE); glReadBuffer(GL_NONE);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) std::fprintf(stderr, "[gl] shadow framebuffer incomplete\n");
            sunRes = res;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }

    void init() {
        const char* vs = R"(#version 330 core
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aN; layout(location=2) in vec2 aUV;
uniform mat4 uM; uniform mat3 uN; uniform mat4 uVP;
out vec3 vN; out vec3 vP; out vec2 vUV;
void main(){ vec4 w = uM*vec4(aPos,1); vP=w.xyz; vN=normalize(uN*aN); vUV=aUV; gl_Position=uVP*w; })";
        const char* fs = R"(#version 330 core
in vec3 vN; in vec3 vP; in vec2 vUV; out vec4 o;
uniform vec3 uColor; uniform float uHL; uniform vec3 uCam; uniform float uUnlit;
uniform vec3 uAmbient; uniform float uSun;
uniform int uNL; uniform vec3 uLP[8]; uniform vec3 uLC[8]; uniform float uLR[8];
// динамические тени
uniform sampler2DShadow uSunShadow; uniform samplerCubeShadow uPCube0; uniform samplerCubeShadow uPCube1; uniform samplerCubeShadow uPCube2; uniform samplerCubeShadow uPCube3;
uniform mat4 uSunVP; uniform vec3 uSunDir; uniform float uSunOn; uniform float uSunRes; uniform float uSunTexel;
uniform float uLSh[8]; uniform float uLFar[4];
uniform int uZone; uniform int uLZone[8]; uniform float uRoomAmb;   // зоны света: комната = своя зона, снаружи 0
float sunShadow(vec3 N){
  if(uSunOn<0.5) return 1.0;
  float ndl = max(dot(N,uSunDir),0.0);
  vec3 p = vP + N*(uSunTexel*1.5);                       // сдвиг вдоль нормали убирает «рябь» теней
  vec4 lp = uSunVP*vec4(p,1.0); vec3 pc = lp.xyz/lp.w*0.5+0.5;
  if(pc.x<0.0||pc.x>1.0||pc.y<0.0||pc.y>1.0||pc.z>1.0) return 1.0;
  float bias = 0.0002 + 0.0006*(1.0-ndl);
  float vis = 0.0;
  for(int x=-1;x<=1;x++) for(int y=-1;y<=1;y++) vis += texture(uSunShadow, vec3(pc.xy+vec2(x,y)/uSunRes, pc.z-bias));
  vis /= 9.0;
  float e = min(min(pc.x,1.0-pc.x),min(pc.y,1.0-pc.y));
  return mix(1.0, vis, smoothstep(0.0,0.08,e));         // плавное затухание на краю карты
}
float pointShadow(int k, vec3 lpos, float fp, vec3 N){
  vec3 d = (vP + N*0.05) - lpos; vec3 ad = abs(d); float m = max(ad.x,max(ad.y,ad.z));
  m -= 0.04 + 0.01*m; float nr = 0.1;
  if(m>=fp) return 1.0;
  float ref = ((fp+nr)/(fp-nr) - 2.0*fp*nr/((fp-nr)*m))*0.5+0.5;
  vec3 t1 = normalize(cross(d, abs(d.y)>0.9*length(d) ? vec3(1.0,0.0,0.0) : vec3(0.0,1.0,0.0))); vec3 t2 = normalize(cross(d,t1)); float e = 0.012*m;
  float v = 0.0;
  if(k==0){ v += texture(uPCube0,vec4(d,ref)); v += texture(uPCube0,vec4(d+t1*e,ref)); v += texture(uPCube0,vec4(d-t1*e,ref)); v += texture(uPCube0,vec4(d+t2*e,ref)); v += texture(uPCube0,vec4(d-t2*e,ref)); }
  else if(k==1){ v += texture(uPCube1,vec4(d,ref)); v += texture(uPCube1,vec4(d+t1*e,ref)); v += texture(uPCube1,vec4(d-t1*e,ref)); v += texture(uPCube1,vec4(d+t2*e,ref)); v += texture(uPCube1,vec4(d-t2*e,ref)); }
  else if(k==2){ v += texture(uPCube2,vec4(d,ref)); v += texture(uPCube2,vec4(d+t1*e,ref)); v += texture(uPCube2,vec4(d-t1*e,ref)); v += texture(uPCube2,vec4(d+t2*e,ref)); v += texture(uPCube2,vec4(d-t2*e,ref)); }
  else         { v += texture(uPCube3,vec4(d,ref)); v += texture(uPCube3,vec4(d+t1*e,ref)); v += texture(uPCube3,vec4(d-t1*e,ref)); v += texture(uPCube3,vec4(d+t2*e,ref)); v += texture(uPCube3,vec4(d-t2*e,ref)); }
  return v/5.0;
}
// слои материала грани (до 4)
uniform sampler2D uTex0; uniform sampler2D uTex1; uniform sampler2D uTex2; uniform sampler2D uTex3;
uniform int uNLay; uniform vec3 uLTint[4]; uniform vec2 uLScale[4]; uniform vec2 uLOff[4];
uniform float uLOp[4]; uniform float uLMode[4]; uniform float uLWorld[4]; uniform float uLHas[4]; uniform vec2 uFaceSize;
vec4 samp(int i, vec2 uv){ if(i==0) return texture(uTex0,uv); if(i==1) return texture(uTex1,uv); if(i==2) return texture(uTex2,uv); return texture(uTex3,uv); }
void main(){
  vec3 base = uColor;
  for(int i=0;i<4;i++){
    if(i>=uNLay) break;
    vec2 uv = vUV*(uLWorld[i]>0.5 ? uFaceSize : vec2(1.0))*uLScale[i] + uLOff[i];
    vec4 t = uLHas[i]>0.5 ? samp(i,uv) : vec4(1.0);
    vec3 lc = t.rgb*uLTint[i]; float a = t.a*uLOp[i];
    if(uLMode[i]<0.5) base = mix(base, lc, a);
    else if(uLMode[i]<1.5) base = mix(base, base*lc, a);
    else base += lc*a;
  }
  vec3 N = normalize(vN); vec3 V = normalize(uCam-vP);
  vec3 Ls = uSunDir;
  float sv = (uZone == 0) ? sunShadow(N) : 0.0;                 // солнце светит только снаружи: внутри комнат его нет
  vec3 light = uAmbient*(uZone != 0 ? uRoomAmb : 1.0) + vec3(uSun*max(dot(N,Ls),0.0)*sv);
  vec3 spec = vec3(pow(max(dot(N,normalize(Ls+V)),0.0),32.0)*0.25*uSun*sv);
  for(int i=0;i<uNL;i++){
    if(uLZone[i] != uZone) continue;                            // свет не проходит сквозь стены комнат ни внутрь, ни наружу
    vec3 Lv = uLP[i]-vP; float dist = length(Lv); vec3 Ld = Lv/max(dist,1e-4);
    float a = clamp(1.0-dist/uLR[i],0.0,1.0); a *= a;
    float vis = 1.0;
    if(uLSh[i] > -0.5){ int k = int(uLSh[i]+0.5); vis = pointShadow(k, uLP[i], uLFar[k], N); }
    light += uLC[i]*max(dot(N,Ld),0.0)*a*vis;
    spec  += uLC[i]*pow(max(dot(N,normalize(Ld+V)),0.0),32.0)*0.25*a*vis;
  }
  vec3 c = base*light+spec;
  if(uUnlit>0.5) c = uColor;
  c = mix(c, vec3(1.0,0.7,0.1), uHL*0.5);
  o = vec4(c,1.0); })";
        prog = glCreateProgram();
        GLuint a = compile(GL_VERTEX_SHADER, vs), b = compile(GL_FRAGMENT_SHADER, fs);
        glAttachShader(prog, a); glAttachShader(prog, b); glLinkProgram(prog);
        glUseProgram(prog);
        for (int i = 0; i < 4; i++) glUniform1i(uniform(prog, ("uTex" + std::to_string(i)).c_str()), i);
        glUniform1i(uniform(prog, "uSunShadow"), 4); glUniform1i(uniform(prog, "uPCube0"), 5); glUniform1i(uniform(prog, "uPCube1"), 6); glUniform1i(uniform(prog, "uPCube2"), 7); glUniform1i(uniform(prog, "uPCube3"), 8);
        // шейдер прохода теней: только глубина
        const char* dvs = "#version 330 core\nlayout(location=0) in vec3 aPos; uniform mat4 uM; uniform mat4 uVP; void main(){ gl_Position = uVP*uM*vec4(aPos,1.0); }";
        const char* dfs = "#version 330 core\nvoid main(){}";
        depthProg = glCreateProgram(); GLuint da = compile(GL_VERTEX_SHADER, dvs), db = compile(GL_FRAGMENT_SHADER, dfs);
        glAttachShader(depthProg, da); glAttachShader(depthProg, db); glLinkProgram(depthProg);
        glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);

        glEnable(GL_DEPTH_TEST);
    }

    void draw(Scene& s, const glm::mat4& view, const glm::mat4& proj, glm::vec3 cam, int selected, int skipId, bool gizmos) {
        glClearColor(0.45f * (0.2f + s.sun), 0.62f * (0.2f + s.sun), 0.85f * (0.2f + s.sun), 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glUseProgram(prog);
        auto U = [&](const char* n) { return uniform(prog, n); };
        // World matrices are computed at most once per entity during this frame,
        // even when the same object participates in several shadow and color passes.
        std::unordered_map<int, glm::mat4> worldCache;
        worldCache.reserve(s.ents.size());
        auto worldOf = [&](const Entity& e) -> const glm::mat4& {
            auto it = worldCache.find(e.id);
            if (it != worldCache.end()) return it->second;
            return worldCache.emplace(e.id, s.world(e)).first->second;
        };
        glUniformMatrix4fv(U("uVP"), 1, GL_FALSE, glm::value_ptr(proj * view));
        glUniform3fv(U("uCam"), 1, glm::value_ptr(cam));
        glUniform3fv(U("uAmbient"), 1, glm::value_ptr(s.ambient)); glUniform1f(U("uSun"), s.sun);

        ensureRooms(s, true);
        const bool iso = s.lightIsolation && s.rooms;   // изоляция света включена и комнаты есть
        // до 8 ближайших к камере источников света
        struct Lt { glm::vec3 p, c; float r, d; bool sh; int zone; }; std::vector<Lt> ls;
        for (auto& [k, e] : s.ents) if (e.type == "light" && e.intensity > 0.001f) {
            glm::vec3 p = glm::vec3(worldOf(e)[3]); ls.push_back({p, e.color * e.intensity, e.range, glm::length(p - cam), e.shadow, iso ? s.rooms->zoneAt(p) : 0});
        }
        std::sort(ls.begin(), ls.end(), [](const Lt& a, const Lt& b) { return a.d < b.d; });
        if (ls.size() > 8) ls.resize(8);
        glm::vec3 lp[8], lc[8]; float lr[8];
        for (size_t i = 0; i < ls.size(); i++) { lp[i] = ls[i].p; lc[i] = ls[i].c; lr[i] = ls[i].r; }
        glUniform1i(U("uNL"), (int)ls.size());
        if (!ls.empty()) { glUniform3fv(U("uLP"), (GLsizei)ls.size(), &lp[0].x); glUniform3fv(U("uLC"), (GLsizei)ls.size(), &lc[0].x); glUniform1fv(U("uLR"), (GLsizei)ls.size(), lr); }

        // ---------- динамические тени: карты глубины перерисовываются каждый кадр ----------
        float lsh[8], lfar[4] = {1.f, 1.f, 1.f, 1.f}; int lzone[8] = {0, 0, 0, 0, 0, 0, 0, 0}; for (int i = 0; i < 8; i++) lsh[i] = -1.f;
        for (size_t i = 0; i < ls.size(); i++) lzone[i] = ls[i].zone;
        glm::mat4 sunVP(1.f); float sunTexel = 0.1f; bool sunOn = false;
        GLint vpOld[4]; glGetIntegerv(GL_VIEWPORT, vpOld);
        if (s.shadows) {
            ensureShadowMaps(std::max(512, std::min(4096, s.shadowRes)));
            glUseProgram(depthProg);
            glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(2.f, 4.f);
            auto drawCasters = [&](const glm::mat4& vpm, const glm::vec3* lightPos, float lightRange) {
                glUniformMatrix4fv(uniform(depthProg, "uVP"), 1, GL_FALSE, glm::value_ptr(vpm));
                for (auto& [k, e] : s.ents) {
                    if (e.type != "mesh" || e.mesh == "none" || !e.shadow || e.room) continue;
                    const MeshData& md = getMesh(e); glm::mat4 m = worldOf(e) * glm::scale(glm::mat4(1), e.scale);
                    if (lightPos) {   // у лампы: пропускаем объекты вне её радиуса
                        float rad = md.bound * std::max(e.scale.x, std::max(e.scale.y, e.scale.z));
                        if (glm::length(glm::vec3(m[3]) - *lightPos) > lightRange + rad) continue;
                    }
                    GLMesh& g = gl(md); glBindVertexArray(g.vao);
                    glUniformMatrix4fv(uniform(depthProg, "uM"), 1, GL_FALSE, glm::value_ptr(m)); glDrawArrays(GL_TRIANGLES, 0, g.verts);
                }
                if (s.rooms) for (size_t bi = 0; bi < s.rooms->buckets.size(); bi++) {   // стены комнат отбрасывают тени (обе поверхности)
                    const RoomBucket& b = s.rooms->buckets[bi]; const Entity* re = s.get(b.ent); if (!re || !re->shadow) continue;
                    if (lightPos) { glm::vec3 c = (b.lo + b.hi) * 0.5f; if (glm::length(c - *lightPos) > lightRange + glm::length(b.hi - b.lo) * 0.5f) continue; }
                    GLMesh& g = roomMesh(*s.rooms, bi); glBindVertexArray(g.vao);
                    glUniformMatrix4fv(uniform(depthProg, "uM"), 1, GL_FALSE, glm::value_ptr(glm::mat4(1.f))); glDrawArrays(GL_TRIANGLES, 0, g.verts);
                }
            };
            // солнце: ортографическая карта вокруг камеры, привязка к сетке текселей убирает мерцание краёв при движении
            glm::vec3 L = s.sunDir(); float Rr = std::max(5.f, s.shadowDist);
            glm::vec3 fw = -glm::vec3(view[0][2], view[1][2], view[2][2]), fh(fw.x, 0, fw.z);
            fh = glm::length(fh) > 1e-3f ? glm::normalize(fh) : glm::vec3(0, 0, -1);
            glm::vec3 center = cam + fh * Rr * 0.4f; center.y = cam.y - 1.5f;
            glm::vec3 up = std::abs(L.y) > 0.99f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
            glm::mat4 lv = glm::lookAt(center + L * Rr * 2.f, center, up), lpj = glm::ortho(-Rr, Rr, -Rr, Rr, 0.1f, Rr * 4.f);
            glm::vec4 sc = lpj * lv * glm::vec4(center, 1); float tx = 2.f / sunRes;
            sunVP = glm::translate(glm::mat4(1), glm::vec3(std::round(sc.x / tx) * tx - sc.x, std::round(sc.y / tx) * tx - sc.y, 0)) * lpj * lv;
            sunTexel = 2.f * Rr / sunRes; sunOn = true;
            glBindFramebuffer(GL_FRAMEBUFFER, sunFbo); glViewport(0, 0, sunRes, sunRes); glClear(GL_DEPTH_BUFFER_BIT);
            glEnable(GL_DEPTH_CLAMP); drawCasters(sunVP, nullptr, 0.f); glDisable(GL_DEPTH_CLAMP);
            // до двух ближайших ламп с включёнными тенями: 6 граней кубической карты
            static const glm::vec3 dirs[6] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}}, ups[6] = {{0,-1,0},{0,-1,0},{0,0,1},{0,0,-1},{0,-1,0},{0,-1,0}};
            int k = 0;
            for (size_t i = 0; i < ls.size() && k < 4; i++) {
                if (!ls[i].sh) continue;
                lsh[i] = (float)k; lfar[k] = ls[i].r;
                glBindFramebuffer(GL_FRAMEBUFFER, pFbo); glViewport(0, 0, pRes, pRes);
                glm::mat4 pr = glm::perspective(glm::radians(90.f), 1.f, 0.1f, ls[i].r);
                for (int f = 0; f < 6; f++) {
                    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, pCube[k], 0);
                    glClear(GL_DEPTH_BUFFER_BIT); drawCasters(pr * glm::lookAt(ls[i].p, ls[i].p + dirs[f], ups[f]), &ls[i].p, ls[i].r);
                }
                k++;
            }
            glDisable(GL_POLYGON_OFFSET_FILL); glBindFramebuffer(GL_FRAMEBUFFER, 0); glViewport(vpOld[0], vpOld[1], vpOld[2], vpOld[3]);
            glUseProgram(prog);
        }
        glUniformMatrix4fv(U("uSunVP"), 1, GL_FALSE, glm::value_ptr(sunVP)); glUniform3fv(U("uSunDir"), 1, glm::value_ptr(s.sunDir()));
        glUniform1f(U("uSunOn"), sunOn ? 1.f : 0.f); glUniform1f(U("uSunRes"), (float)std::max(sunRes, 1)); glUniform1f(U("uSunTexel"), sunTexel);
        glUniform1fv(U("uLSh"), 8, lsh); glUniform1fv(U("uLFar"), 4, lfar); glUniform1iv(U("uLZone"), 8, lzone); glUniform1f(U("uRoomAmb"), iso ? s.roomAmbient : 1.f);
        if (s.shadows) {
            glActiveTexture(GL_TEXTURE4); glBindTexture(GL_TEXTURE_2D, sunTex);
            glActiveTexture(GL_TEXTURE5); glBindTexture(GL_TEXTURE_CUBE_MAP, pCube[0]);
            glActiveTexture(GL_TEXTURE6); glBindTexture(GL_TEXTURE_CUBE_MAP, pCube[1]);
            glActiveTexture(GL_TEXTURE7); glBindTexture(GL_TEXTURE_CUBE_MAP, pCube[2]);
            glActiveTexture(GL_TEXTURE8); glBindTexture(GL_TEXTURE_CUBE_MAP, pCube[3]);
            glActiveTexture(GL_TEXTURE0);
        }

        auto drawRange = [&](const glm::mat4& m, glm::vec3 color, float hl, float unlit, int first, int count) {
            glm::mat3 n = glm::mat3(glm::transpose(glm::inverse(m)));
            glUniformMatrix4fv(U("uM"), 1, GL_FALSE, glm::value_ptr(m)); glUniformMatrix3fv(U("uN"), 1, GL_FALSE, glm::value_ptr(n));
            glUniform3fv(U("uColor"), 1, glm::value_ptr(color)); glUniform1f(U("uHL"), hl); glUniform1f(U("uUnlit"), unlit);
            glDrawArrays(GL_TRIANGLES, first, count);
        };
        // слои одной грани -> uniform'ы и текстурные юниты 0..3
        auto setLayers = [&](const std::vector<Layer>& L, glm::vec2 faceSize) {
            int n = (int)std::min<size_t>(4, L.size());
            glm::vec3 tint[4]; glm::vec2 sc[4], of[4]; float op[4] = {}, md[4] = {}, wd[4] = {}, hs[4] = {};
            for (int i = 0; i < 4; i++) { tint[i] = glm::vec3(1); sc[i] = glm::vec2(1); of[i] = glm::vec2(0); }
            for (int i = 0; i < n; i++) {
                const Layer& l = L[i]; tint[i] = l.tint; sc[i] = l.scale; of[i] = l.offset; op[i] = l.opacity; md[i] = (float)l.mode; wd[i] = l.world ? 1.f : 0.f;
                GLuint t = l.tex.empty() ? 0 : texture(l.tex); hs[i] = t ? 1.f : 0.f;
                glActiveTexture(GL_TEXTURE0 + i); glBindTexture(GL_TEXTURE_2D, t);
            }
            glActiveTexture(GL_TEXTURE0);
            glUniform1i(U("uNLay"), n); glUniform2f(U("uFaceSize"), faceSize.x, faceSize.y);
            glUniform3fv(U("uLTint"), 4, &tint[0].x); glUniform2fv(U("uLScale"), 4, &sc[0].x); glUniform2fv(U("uLOff"), 4, &of[0].x);
            glUniform1fv(U("uLOp"), 4, op); glUniform1fv(U("uLMode"), 4, md); glUniform1fv(U("uLWorld"), 4, wd); glUniform1fv(U("uLHas"), 4, hs);
        };

        for (auto& [k, e] : s.ents) {
            if (e.type != "mesh" || e.mesh == "none" || k == skipId || e.room) continue;
            const MeshData& md = getMesh(e); GLMesh& g = gl(md); glBindVertexArray(g.vao);
            glm::mat4 m = worldOf(e) * glm::scale(glm::mat4(1), e.scale);
            float hl = k == selected ? 1.f : 0.f; bool any = false;
            glUniform1i(U("uZone"), iso ? s.rooms->zoneAt(glm::vec3(m[3])) : 0);   // в какой комнате стоит объект
            for (auto& f : e.faces) if (!f.empty()) any = true;
            if (!any) { glUniform1i(U("uNLay"), 0); drawRange(m, e.color, hl, 0.f, 0, g.verts); continue; }
            glm::vec3 a = glm::abs(e.scale);
            for (int f = 0; f < 6; f++) {          // слоты с разными слоями материала рисуем по отдельности
                if (md.count[f] == 0) continue;
                if (e.faces[f].empty()) glUniform1i(U("uNLay"), 0);
                else setLayers(e.faces[f], glm::vec2(glm::dot(a, md.wU[f]), glm::dot(a, md.wV[f])));   // размер грани в метрах
                drawRange(m, e.color, hl, 0.f, md.first[f], md.count[f]);
            }
        }
        if (s.rooms) for (size_t bi = 0; bi < s.rooms->buckets.size(); bi++) {   // комнаты: сшитая геометрия, снаружи и изнутри свои материалы
            const RoomBucket& b = s.rooms->buckets[bi]; const Entity* re = s.get(b.ent); if (!re) continue;
            GLMesh& g = roomMesh(*s.rooms, bi); glBindVertexArray(g.vao);
            const Faces& FS = b.kind ? re->innerFaces : re->faces; glm::vec3 col = b.kind ? re->innerColor : re->color;
            glUniform1i(U("uZone"), iso ? b.zone : 0);
            if (FS[b.slot].empty()) glUniform1i(U("uNLay"), 0);
            else { const MeshData& md = getMesh(*re); glm::vec3 a = glm::abs(re->scale); setLayers(FS[b.slot], glm::vec2(glm::dot(a, md.wU[b.slot]), glm::dot(a, md.wV[b.slot]))); }
            drawRange(glm::mat4(1.f), col, b.ent == selected ? 1.f : 0.f, 0.f, 0, g.verts);
        }
        glUniform1i(U("uZone"), 0);
        glUniform1i(U("uNLay"), 0);
        if (gizmos) {   // каркасы для света / спавна / триггеров (только в редакторе)
            static Entity boxEnt; const MeshData& bm = getMesh(boxEnt); GLMesh& bg = gl(bm); glBindVertexArray(bg.vao);
            glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
            for (auto& [k, e] : s.ents) {
                if (e.type == "mesh") continue;
                glm::vec3 size = e.type == "trigger" ? e.scale : (e.type == "spawn" ? glm::vec3(0.8f, 1.8f, 0.8f) : glm::vec3(0.4f));
                glm::vec3 col = e.type == "light" ? e.color : (e.type == "spawn" ? glm::vec3(0.2f, 1, 0.3f) : glm::vec3(1, 0.45f, 0.1f));
                drawRange(worldOf(e) * glm::scale(glm::mat4(1), size), col, k == selected ? 1.f : 0.f, 1.f, 0, bg.verts);
            }
            glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        }
    }
};
