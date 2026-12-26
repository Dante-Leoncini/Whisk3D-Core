// Uniforms shared by the desktop and GLES/Vulkan PSX material programs.
struct PSXAtlasLocations {
    GLint world, cascade, boxes, cuts, offset, grid, range, options, local, localOptions;
    void Locate(GLuint program) {
        world=glGetUniformLocation(program,"psxWorld");
        cascade=glGetUniformLocation(program,"psxCascade[0]");
        boxes=glGetUniformLocation(program,"psxBoxes[0]");
        cuts=glGetUniformLocation(program,"psxCuts");
        offset=glGetUniformLocation(program,"psxOffset");
        grid=glGetUniformLocation(program,"psxGrid");
        range=glGetUniformLocation(program,"psxRange");
        options=glGetUniformLocation(program,"psxOptions");
        localOptions=glGetUniformLocation(program,"psxLocalOptions[0]");
        local=glGetUniformLocation(program,"psxLocal[0]");
    }
    void Upload(const PSXPixelUniforms& lighting) const {
        const float* a=lighting.atlas;
        if (!a) return;
        glUniformMatrix4fv(world,1,GL_FALSE,a+104);
        glUniformMatrix4fv(cascade,4,GL_FALSE,a);
        glUniform4fv(boxes,4,a+64);
        glUniform4fv(cuts,1,a+80);
        glUniform4fv(offset,1,a+88);
        glUniform4fv(range,1,a+92);
        glUniform4fv(options,1,a+96);
        glUniform4fv(grid,1,a+120);
        glUniform4fv(localOptions,(int)lighting.surface[3],lighting.localOptions[0]);
        glUniform4fv(local,(int)lighting.surface[3],lighting.localShadow[0]);
    }
};
