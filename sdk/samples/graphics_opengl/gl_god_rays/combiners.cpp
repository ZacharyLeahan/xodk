// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// The register combiners' calls (combiners.hpp).

#include "combiners.hpp"

namespace god_rays {

void SetCombinerSum(int stage, GLenum portion, const std::array<CombinerInput, 4> &inputs, GLenum output, GLenum scale)
{
    auto combiner = static_cast<GLenum>(GL_COMBINER0_NV + stage);
    for (int index = 0; index < 4; index++) {
        CombinerInput input = inputs[index];
        // The alpha portion reads alphas; zero and one have them too.
        if (portion == GL_ALPHA && input.source == GL_ZERO)
            input.usage = GL_ALPHA;
        glCombinerInputNV(combiner, portion, static_cast<GLenum>(GL_VARIABLE_A_NV + index), input.source, input.mapping, input.usage);
    }
    glCombinerOutputNV(combiner, portion, GL_DISCARD_NV, GL_DISCARD_NV, output, scale, GL_NONE, GL_FALSE, GL_FALSE, GL_FALSE);
}

void DisableCombinerPortion(int stage, GLenum portion)
{
    glCombinerOutputNV(static_cast<GLenum>(GL_COMBINER0_NV + stage), portion, GL_DISCARD_NV, GL_DISCARD_NV, GL_DISCARD_NV, GL_NONE, GL_NONE, GL_FALSE,
                       GL_FALSE, GL_FALSE);
}

void SetFinalCombiner(const std::array<CombinerInput, 4> &inputs, CombinerInput alpha)
{
    for (int index = 0; index < 4; index++)
        glFinalCombinerInputNV(static_cast<GLenum>(GL_VARIABLE_A_NV + index), inputs[index].source, inputs[index].mapping, inputs[index].usage);
    glFinalCombinerInputNV(GL_VARIABLE_E_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_F_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_G_NV, alpha.source, alpha.mapping, GL_ALPHA);
}

}  // namespace god_rays
