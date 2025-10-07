#pragma once

const char* vertexShaderSource = R"(
#version 330 core
layout (location = 0) in vec3 aPos;
layout (location = 1) in vec2 aTexCoord;

out vec2 TexCoord;
out vec3 FragPos;

uniform mat4 model;
uniform mat4 view;
uniform mat4 projection;

void main() {
    FragPos = vec3(model * vec4(aPos, 1.0));
    TexCoord = aTexCoord;
    gl_Position = projection * view * vec4(FragPos, 1.0);
}
)";

const char* fragmentShaderSource = R"(
#version 330 core
out vec4 FragColor;

in vec2 TexCoord;
in vec3 FragPos;

uniform sampler2D tileTexture;
uniform vec3 lightDir;

void main() {
    vec3 norm = normalize(FragPos);
    float diff = max(dot(norm, lightDir), 0.3);
    vec4 texColor = texture(tileTexture, TexCoord);
    FragColor = vec4(texColor.rgb * diff, texColor.a);
}
)";