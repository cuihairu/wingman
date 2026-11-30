// Add line numbers to all code blocks

const fs = require('fs');
const path = require('path');

const apiDir = path.join(__dirname, '../api');

function convertFile(filePath) {
  let content = fs.readFileSync(filePath, 'utf8');
  let modified = false;

  // Replace ```python with ```python:line-numbers
  const pythonRegex = /```python\n/g;
  if (pythonRegex.test(content)) {
    content = content.replace(pythonRegex, '```python:line-numbers\n');
    modified = true;
  }

  // Replace ```lua with ```lua:line-numbers
  const luaRegex = /```lua\n/g;
  if (luaRegex.test(content)) {
    content = content.replace(luaRegex, '```lua:line-numbers\n');
    modified = true;
  }

  // Replace ```typescript with ```typescript:line-numbers
  const tsRegex = /```typescript\n/g;
  if (tsRegex.test(content)) {
    content = content.replace(tsRegex, '```typescript:line-numbers\n');
    modified = true;
  }

  if (modified) {
    fs.writeFileSync(filePath, content, 'utf8');
    console.log(`✓ Updated: ${path.basename(filePath)}`);
    return true;
  }
  return false;
}

// Process all API docs
const files = fs.readdirSync(apiDir).filter(f => f.endsWith('.md'));
let count = 0;

files.forEach(file => {
  const filePath = path.join(apiDir, file);
  if (convertFile(filePath)) {
    count++;
  }
});

console.log(`\nUpdated ${count} files`);
