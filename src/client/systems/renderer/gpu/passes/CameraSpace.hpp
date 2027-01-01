#pragma once
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

// World coordinates are too coarse for 32-bit floats: the graphics card gets positions from the camera.
namespace perlin::gpu {
    // The rest is subtracted last: the two big numbers leave a small one, which has room for it.
    inline glm::mat4 FromCamera(glm::mat4 model, const float camera[3], const float rest[3]) {
        for (int axis = 0; axis < 3; ++axis)
            model[3][axis] = model[3][axis] - camera[axis] - rest[axis];
        return model;
    }

    inline glm::mat4 ClipFromCamera(const float clipFromWorld[16], const float camera[3]) {
        return glm::translate(glm::make_mat4(clipFromWorld), glm::make_vec3(camera));
    }
}
